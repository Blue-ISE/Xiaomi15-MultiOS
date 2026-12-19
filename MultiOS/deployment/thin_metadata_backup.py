# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Cold Thin A metadata copies on ordinary files, never a device writer.

The caller must authenticate the deployment and a current cold data generation,
hold maintenance exclusion, and supply an immutable metadata export. Equality of
caller-supplied generations is a consistency check, not evidence of quiescence.
Old metadata must not be rolled back over data changed since its capture.
"""
from contextlib import contextmanager
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import re
import selectors
import stat
import subprocess
import time
import uuid
import xml.etree.ElementTree as ET

from .maintenance import exclusive_lock, open_regular_rw, write_all
from .planner import _opened_path, _regular_stream, safe_path
from .transaction import canonical, sha

LIMIT = 16 * 1024**3
CHUNK = 1024**2


class PublicationUncertain(OSError):
    """A complete named object is visible; durable naming was not confirmed.

    Preserve both source and candidate. Do not interpret this as rollback or
    safely retry with another identity. The caller must reconcile the indicated
    object, its trusted binding and bytes, then fsync the containing directory.
    """
    def __init__(self, version, destination=None):
        self.version = version
        self.destination = destination
        self.preserve = True
        self.reconcile_required = True
        self.reconcile = 'preserve candidate; revalidate binding and readback, then fsync parent directory'
        super().__init__('publication naming durability uncertain; preserve and reconcile ' +
                         str(destination if destination is not None else version))


def _digest(value):
    return isinstance(value, str) and bool(re.fullmatch('[0-9a-f]{64}', value)) and value != '0' * 64


def _uuid(value):
    try:
        return isinstance(value, str) and str(uuid.UUID(value)) == value and uuid.UUID(value).int != 0
    except (ValueError, TypeError, AttributeError):
        return False


def validate_binding(value):
    """Validate a *trusted caller's* deployment/data-state record, not hardware."""
    if (not isinstance(value, dict) or set(value) != {'schema', 'pool_uuid', 'profile_sha256', 'disk', 'roles', 'data_state'}
            or type(value['schema']) is not int or value['schema'] != 1
            or not _uuid(value['pool_uuid']) or not _digest(value['profile_sha256'])):
        raise ValueError('exact versioned deployment binding required')
    disk, roles, data = value['disk'], value['roles'], value['data_state']
    if (not isinstance(disk, dict) or set(disk) != {'wwid', 'lun', 'bytes', 'logical_bytes', 'guid'}
            or not _uuid(disk['guid']) or type(disk['lun']) is not int or not 0 <= disk['lun'] <= 7
            or type(disk['bytes']) is not int or not 0 < disk['bytes'] <= 2**63-1
            or type(disk['logical_bytes']) is not int or disk['logical_bytes'] not in (512, 4096)
            or disk['bytes'] % disk['logical_bytes'] or not isinstance(disk['wwid'], str)
            or not 1 <= len(disk['wwid']) <= 255 or any(not 32 <= ord(c) <= 126 for c in disk['wwid'])):
        raise ValueError('bounded stable UFS identity required')
    if not isinstance(roles, dict) or set(roles) != {'metadata', 'data', 'backup'}:
        raise ValueError('three independent physical roles required')
    intervals, guids = [], set()
    for name, role in roles.items():
        if (not isinstance(role, dict) or set(role) != {'guid', 'start512', 'sectors512'}
                or not _uuid(role['guid']) or role['guid'] in guids
                or any(type(role[k]) is not int or role[k] <= 0 for k in ('start512', 'sectors512'))
                or (role['start512'] * 512) % disk['logical_bytes']
                or (role['sectors512'] * 512) % disk['logical_bytes']
                or (role['start512'] + role['sectors512']) * 512 > disk['bytes']):
            raise ValueError('distinct aligned bounded role geometry required')
        guids.add(role['guid']); intervals.append((role['start512'], role['start512'] + role['sectors512']))
    intervals.sort()
    if any(left[1] > right[0] for left, right in zip(intervals, intervals[1:])):
        raise ValueError('physical roles overlap')
    if not 4 * 1024**2 <= roles['metadata']['sectors512'] * 512 <= LIMIT:
        raise ValueError('bounded complete metadata partition required')
    if (not isinstance(data, dict) or set(data) != {'scope', 'epoch', 'generation', 'proof_sha256'}
            or data['scope'] != 'external-cold-data-generation' or not _uuid(data['epoch'])
            or type(data['generation']) is not int or not 0 <= data['generation'] < 2**63
            or not _digest(data['proof_sha256'])):
        raise ValueError('trusted current cold data generation/evidence required')
    return json.loads(canonical(value))


def _linux():
    if os.name != 'posix' or not Path('/proc/self/fd').is_dir():
        raise OSError('durable publication requires Linux directory fsync and FD execution')


def _sync_dir(fd):
    os.fsync(fd)


@contextmanager
def _directory(path):
    path = Path(path).absolute()
    safe_path(path, '.directory-check')
    fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW)
    try:
        if _opened_path(fd) != path:
            raise ValueError('directory changed while opening')
        yield fd
        if _opened_path(fd) != path:
            raise ValueError('directory changed during publication')
    finally:
        os.close(fd)


def _hash_fd(fd):
    digest = hashlib.sha256(); offset = 0
    while True:
        block = os.pread(fd, CHUNK, offset)
        if not block: break
        digest.update(block); offset += len(block)
    return {'bytes': offset, 'sha256': digest.hexdigest()}


@contextmanager
def _file(directory, name):
    fd = os.open(name, os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW | os.O_NONBLOCK, dir_fd=directory)
    try:
        before = os.fstat(fd)
        if not stat.S_ISREG(before.st_mode) or before.st_nlink != 1:
            raise ValueError('single-link ordinary backup file required')
        yield fd
        after = os.fstat(fd)
        if (before.st_dev, before.st_ino, before.st_size, before.st_mtime_ns) != (
                after.st_dev, after.st_ino, after.st_size, after.st_mtime_ns):
            raise ValueError('backup file changed while reading')
    finally:
        os.close(fd)


@dataclass(frozen=True)
class PinnedTools:
    """Real multicall pdata_tools path/digest, not its thin_check symlink."""
    path: Path
    sha256: str
    # Optional borrowed lease from the native maintenance caller. Transport
    # only: this field does not authenticate a lock or a physical deployment.
    maintenance_fd: int | None = None

    def inspect(self, metadata_fd):
        path = Path(self.path).absolute(); safe_path(path.parent, path.name)
        if not _digest(self.sha256): raise ValueError('pinned tool SHA256 required')
        results = {}
        with _regular_stream(path, path.parent) as (stream, info):
            if info.st_nlink != 1 or hashlib.file_digest(stream, 'sha256').hexdigest() != self.sha256:
                raise ValueError('upstream checker differs from pinned executable')
            for name, flags in (('thin_check', []), ('thin_dump', ['--skip-mappings'])):
                code, body, error = _run_tool(name, flags, stream.fileno(), metadata_fd, self.maintenance_fd)
                if code:
                    raise ValueError(name + ' failed: ' + error.decode(errors='replace')[:1000])
                results[name] = {'returncode': code, 'stdout_sha256': sha(body), 'stderr_sha256': sha(error)}
                if name == 'thin_dump':
                    try:
                        root = ET.fromstring(body)
                        devices = list(root)
                        if root.tag != 'superblock' or len(devices) != 1 or devices[0].tag != 'device' or devices[0].get('dev_id') != '1':
                            raise ValueError('exactly existing LV A ID1 required')
                        results['superblock'] = {key: int(root.attrib[key]) for key in ('transaction', 'data_block_size', 'nr_data_blocks')}
                    except (ET.ParseError, KeyError, TypeError) as error:
                        raise ValueError('bounded upstream superblock summary required') from error
        results['executable_sha256'] = self.sha256
        return results


def _run_tool(name, flags, executable, metadata, maintenance=None):
    """Bound both output streams while running; never spill unbounded dumps."""
    inherited=(executable,metadata)
    if maintenance is not None:
        if type(maintenance) is not int or maintenance<3 or maintenance in inherited:
            raise ValueError('distinct borrowed maintenance FD required')
        os.fstat(maintenance)  # Refuse a closed lease before launching anything.
        inherited+=(maintenance,)
    with subprocess.Popen([name, *flags, '/proc/self/fd/' + str(metadata)],
            executable='/proc/self/fd/' + str(executable), pass_fds=inherited,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE) as process:
        output = {process.stdout: bytearray(), process.stderr: bytearray()}
        try:
            with selectors.DefaultSelector() as selector:
                for stream in output: selector.register(stream, selectors.EVENT_READ)
                deadline = time.monotonic() + 120
                while selector.get_map():
                    remaining = deadline - time.monotonic()
                    if remaining <= 0: raise subprocess.TimeoutExpired(name, 120)
                    for key, _ in selector.select(remaining):
                        block = os.read(key.fileobj.fileno(), 65537 - len(output[key.fileobj]))
                        if not block: selector.unregister(key.fileobj)
                        else:
                            output[key.fileobj].extend(block)
                            if len(output[key.fileobj]) > 65536:
                                raise ValueError('bounded upstream diagnostic output required')
                code = process.wait(timeout=max(0.01, deadline - time.monotonic()))
            return code, bytes(output[process.stdout]), bytes(output[process.stderr])
        except BaseException:
            process.kill(); process.wait()
            raise


def _inspect(fd, state, tools):
    if os.fstat(fd).st_size != state['roles']['metadata']['sectors512'] * 512:
        raise ValueError('complete metadata role bytes required')
    before = _hash_fd(fd)
    if before['bytes'] != state['roles']['metadata']['sectors512'] * 512:
        raise ValueError('complete metadata role bytes required')
    result = tools.inspect(fd)
    summary = result['superblock']
    if (summary['data_block_size'] <= 0 or summary['nr_data_blocks'] <= 0
            or summary['data_block_size'] * 512 * summary['nr_data_blocks'] != state['roles']['data']['sectors512'] * 512):
        raise ValueError('upstream metadata/data geometry differs from deployment')
    if _hash_fd(fd) != before:
        raise ValueError('metadata changed during upstream inspection')
    return before, result


def publish(metadata, store, binding, tools):
    """Publish immutable version from a cold ordinary-file export.

    Failures before rename retain .pending-* evidence. Failures confirming the
    parent directory after rename raise PublicationUncertain with the visible
    version; no deletion/rollback is attempted. No retention deletion or mutable
    latest pointer is used. The store must be an independently provisioned
    backup FS; this component cannot prove the caller's physical separation.
    """
    _linux(); state = validate_binding(binding)
    source, store = Path(metadata).absolute(), Path(store).absolute()
    safe_path(source.parent, source.name)
    with exclusive_lock(store, 'publication.lock'), _directory(store) as root:
        pending = '.pending-' + uuid.uuid4().hex
        version = 'v-' + uuid.uuid4().hex
        os.mkdir(pending, 0o700, dir_fd=root)
        folder = os.open(pending, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW, dir_fd=root)
        try:
            target = os.open('metadata.raw', os.O_RDWR | os.O_CREAT | os.O_EXCL | os.O_CLOEXEC | os.O_NOFOLLOW, 0o600, dir_fd=folder)
            try:
                with _regular_stream(source, source.parent) as (stream, info):
                    if info.st_nlink != 1 or info.st_size != state['roles']['metadata']['sectors512'] * 512:
                        raise ValueError('complete single-link ordinary metadata export required')
                    while block := stream.read(CHUNK): write_all(target, block)
                os.fsync(target)
                digest, report = _inspect(target, state, tools)
            finally: os.close(target)
            record = dict(schema=1, version=version, binding=state, metadata=digest, tools=report,
                          scope='ordinary-file-cold-copy', requires_exclusive_cold_caller=True, device_write_allowed=False)
            record['record_sha256'] = sha(canonical(record))
            manifest = os.open('manifest.json', os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_CLOEXEC | os.O_NOFOLLOW, 0o600, dir_fd=folder)
            try: write_all(manifest, canonical(record) + b'\n'); os.fsync(manifest)
            finally: os.close(manifest)
            # Independent file opens/readback before publication.
            with _file(folder, 'metadata.raw') as check:
                if _hash_fd(check) != digest: raise ValueError('backup readback mismatch')
            with _file(folder, 'manifest.json') as check:
                if os.pread(check, 65537, 0) != canonical(record) + b'\n': raise ValueError('manifest readback mismatch')
            _sync_dir(folder)
            if (store / version).exists(): raise FileExistsError(version)
            os.rename(pending, version, src_dir_fd=root, dst_dir_fd=root)
            try: _sync_dir(root)
            except OSError as error: raise PublicationUncertain(version) from error
            return version
        finally: os.close(folder)


def stage_restore(store, version, current_binding, output, tools):
    """Validate an exact current data pairing and create a NEW ordinary file.

    Never repairs, writes block devices, or authorizes activation. A current
    data-generation proof must come from the maintenance caller independently
    of this backup manifest, including after a crash. Unknown state must stop.
    """
    _linux(); current = validate_binding(current_binding)
    if not isinstance(version, str) or not re.fullmatch('v-[0-9a-f]{32}', version):
        raise ValueError('canonical published version required')
    output = Path(output).absolute(); safe_path(output.parent, output.name)
    if output.exists(): raise FileExistsError(output)
    with _directory(store) as root:
        folder = os.open(version, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW, dir_fd=root)
        try:
            with _file(folder, 'manifest.json') as manifest:
                raw = os.pread(manifest, 65537, 0)
                if len(raw) > 65536: raise ValueError('bounded manifest required')
                record = json.loads(raw)
            if (not isinstance(record, dict) or set(record) != {'schema', 'version', 'binding', 'metadata', 'tools', 'scope',
                    'requires_exclusive_cold_caller', 'device_write_allowed', 'record_sha256'}
                    or type(record['schema']) is not int or record['schema'] != 1 or record['version'] != version
                    or canonical(record['binding']) != canonical(current)
                    or record['scope'] != 'ordinary-file-cold-copy' or record['requires_exclusive_cold_caller'] is not True
                    or record['device_write_allowed'] is not False
                    or record['record_sha256'] != sha(canonical({k: v for k, v in record.items() if k != 'record_sha256'}))):
                raise ValueError('backup differs from trusted current deployment/data generation')
            with _file(folder, 'metadata.raw') as source:
                digest, report = _inspect(source, current, tools)
                if digest != record['metadata'] or report != record['tools']:
                    raise ValueError('backup metadata or checker evidence changed')
                staging = output.parent / ('.restore-' + uuid.uuid4().hex + '.pending')
                with _directory(output.parent) as directory:
                    target = open_regular_rw(staging, output.parent, os.O_CREAT | os.O_EXCL)
                    try:
                        offset = 0
                        while block := os.pread(source, CHUNK, offset):
                            write_all(target, block); offset += len(block)
                        os.fsync(target)
                    finally: os.close(target)
                    with _file(directory, staging.name) as check:
                        if _hash_fd(check) != digest: raise ValueError('restore staging readback mismatch')
                    # Atomic no-overwrite publication. Failed copies keep only
                    # their .pending evidence, never a partial named output.
                    os.link(staging.name, output.name, src_dir_fd=directory,
                            dst_dir_fd=directory, follow_symlinks=False)
                    try:
                        os.unlink(staging.name, dir_fd=directory)
                        _sync_dir(directory)
                    except OSError as error:
                        raise PublicationUncertain(version, output) from error
            return dict(metadata=digest, binding=current, requires_exclusive_cold_caller=True, device_write_allowed=False)
        finally: os.close(folder)
