# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""OS4 A / PixelOS B 双来源挂载候选生成；离线、无设备执行功能。"""
import argparse
from contextlib import contextmanager, ExitStack
import hashlib
import io
import json
import os
from pathlib import Path
import re
import stat


SOURCE_SHA256 = 'e6115cc44ad0e37d6a02a4022d8c5f727f172e2277e7086e4c53cceb7dcc4c1a'
DATA_DEVICE = '/dev/block/mapper/multios-data-a'
ORIGINAL_DATA = '/dev/block/bootdevice/by-name/userdata'
METADATA_DEVICE = '/dev/block/by-name/metadata'
PROFILES = {
    'os4-a': dict(name='OS4 4.1.2', slot='a', source_sha256=SOURCE_SHA256,
                 data_device=DATA_DEVICE, metadata_device=METADATA_DEVICE,
                 filesystems=['f2fs', 'mifs']),
    'pixelos-b': dict(name='PixelOS 17.0-20261023-0709', slot='b',
                      source_sha256='20d259a38ff5978eed0e9a7df9bef67594585f16d8d97f710eb159e91e1e7404',
                      data_device='/dev/block/mapper/multios-data-b',
                      metadata_device='/dev/block/by-name/metadata2', filesystems=['f2fs']),
}
BLOCKED_GATES = (
    'native_activation_helper', 'init_fail_closed_gate', 'selinux_enforcing_integration',
    'os4_android17_policy_kernel_features',
    'avb_and_image_packaging', 'physical_capacity_hard_protection',
    'pixelos_b_integration_and_metadata', 'android_wrapped_key_hardware',
    'effective_fstab_after_mipatch', 'vold_recovery_no_format_acceptance',
    'maintenance_install_and_update_acceptance',
)


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def _profile(name):
    if not isinstance(name, str) or name not in PROFILES:
        raise ValueError('explicit known ROM/slot profile required')
    return PROFILES[name]


def _row(line):
    stripped = line.strip()
    if not stripped or stripped.startswith(b'#'):
        return None
    fields = stripped.split()
    if len(fields) != 5:
        raise ValueError('exactly five fstab columns required')
    return [x.decode('ascii') for x in fields]


def _flags(field):
    values = field.split(',')
    if not all(values) or len(values) != len(set(values)):
        raise ValueError('empty or duplicate fstab flags')
    return values


def _initialization(profile, mode):
    if not isinstance(mode, str) or mode not in ('existing', 'first-install'):
        raise ValueError('explicit existing or first-install data initialization required')
    _profile(profile)
    return mode


def verify_fstab(original, candidate, profile='os4-a', *, data_initialization='existing'):
    """逐字段独立核对允许差异；此函数不能给来源或手机运行签发许可。"""
    selected = _profile(profile)
    mode = _initialization(profile, data_initialization)
    if not isinstance(original, bytes) or not isinstance(candidate, bytes):
        raise ValueError('raw source and candidate bytes required')
    before, after = original.splitlines(keepends=True), candidate.splitlines(keepends=True)
    if len(before) != len(after):
        raise ValueError('fstab line count changed')
    filesystems, metadata_count = [], 0
    for old_line, new_line in zip(before, after):
        old, new = _row(old_line), _row(new_line)
        if old is None or old[1] not in ('/data', '/metadata'):
            if old_line != new_line:
                raise ValueError('unrelated fstab bytes changed')
            continue
        if new is None or old[1:4] != new[1:4]:
            raise ValueError('mount point, filesystem or mount options changed')
        old_flags, new_flags = _flags(old[4]), _flags(new[4])
        first_f2fs = mode == 'first-install' and old[1:3] == ['/data', 'f2fs']
        expected_flags = old_flags if first_f2fs else [x for x in old_flags if x != 'formattable']
        if old_flags.count('formattable') != 1 or new_flags != expected_flags:
            raise ValueError('formatting flags differ from the explicit initialization contract')
        if old[1] == '/metadata':
            metadata_count += 1
            if (old[0] != METADATA_DEVICE or new[0] != selected['metadata_device'] or old[2] != 'f2fs' or
                    'first_stage_mount' not in new_flags or 'latemount' in new_flags):
                raise ValueError('profile physical first-stage metadata contract violated')
        else:
            filesystems.append(new[2])
            required = {
                'latemount', 'wait', 'check', 'quota', 'reservedsize=128M', 'checkpoint=fs',
                'fileencryption=aes-256-xts:aes-256-cts:v2+inlinecrypt_optimized+wrappedkey_v0',
                'metadata_encryption=aes-256-xts:wrappedkey_v0',
                'keydirectory=/metadata/vold/metadata_encryption',
                'sysfs_path=/sys/devices/platform/soc/1d84000.ufshc',
            }
            if (old[0] != ORIGINAL_DATA or new[0] != selected['data_device'] or not required.issubset(new_flags) or
                    'first_stage_mount' in new_flags or 'nofail' in new_flags or
                    'inlinecrypt' not in _flags(new[3])):
                raise ValueError('data source, activation stage or encryption contract violated')
    if filesystems != selected['filesystems'] or metadata_count != 1:
        raise ValueError('profile data candidates and one metadata entry required')
    return dict(data_filesystems=filesystems, data_device=selected['data_device'],
                metadata_device=selected['metadata_device'], fstab_formattable=mode == 'first-install',
                formattable_mounts=['/data:f2fs'] if mode == 'first-install' else [])


def _transform(source, profile, *, data_initialization='existing'):
    selected = _profile(profile)
    mode = _initialization(profile, data_initialization)
    result = []
    for line in source.splitlines(keepends=True):
        fields = _row(line)
        if fields is None or fields[1] not in ('/data', '/metadata'):
            result.append(line)
            continue
        # Preserve spacing, line endings and the complete unrelated columns.
        parts = re.split(rb'(\s+)', line)
        positions = [i for i, x in enumerate(parts) if x and not x.isspace()]
        if len(positions) != 5:
            raise ValueError('unexpected protected-row lexical structure')
        if fields[1] == '/data':
            parts[positions[0]] = selected['data_device'].encode('ascii')
        else:
            parts[positions[0]] = selected['metadata_device'].encode('ascii')
        flags = _flags(fields[4])
        if mode != 'first-install' or fields[1:3] != ['/data', 'f2fs']:
            parts[positions[4]] = ','.join(x for x in flags if x != 'formattable').encode('ascii')
        result.append(b''.join(parts))
    candidate = b''.join(result)
    verify_fstab(source, candidate, profile=profile, data_initialization=mode)
    return candidate


def compile_fstabs(vendor, ramdisk, profile='os4-a', *, data_initialization='existing'):
    """两个原件目前字节相同，但每个角色必须独立提供、绑定和交付。"""
    sources = dict(vendor=vendor, ramdisk=ramdisk)
    selected = _profile(profile)
    mode = _initialization(profile, data_initialization)
    for role, data in sources.items():
        if not isinstance(data, bytes) or _sha(data) != selected['source_sha256']:
            raise ValueError('unknown or changed ' + selected['name'] + ' fstab source: ' + role)
    return {role: _transform(data, profile, data_initialization=mode) for role, data in sources.items()}


def _safe_path(path, missing_leaf=False):
    # abspath does not resolve a symlink before we have a chance to reject it.
    path = Path(os.path.abspath(path))
    for part in [*reversed(path.parents), path]:
        try:
            st = part.lstat()
        except FileNotFoundError:
            if missing_leaf and part == path:
                continue
            raise
        if stat.S_ISLNK(st.st_mode) or getattr(st, 'st_file_attributes', 0) & 0x400:
            raise ValueError('links/reparse points are not accepted: ' + str(part))
        if part != path and not stat.S_ISDIR(st.st_mode):
            raise ValueError('path ancestor is not a directory')
    return path


def _read_source(path):
    path = _safe_path(path)
    before = path.stat()
    if not stat.S_ISREG(before.st_mode):
        raise ValueError('regular source file required')
    stamp = lambda s: (s.st_dev, s.st_ino, s.st_size, s.st_mtime_ns, s.st_ctime_ns)
    with path.open('rb') as f:
        if stamp(os.fstat(f.fileno())) != stamp(before):
            raise ValueError('source replaced before read')
        data = f.read()
        if stamp(os.fstat(f.fileno())) != stamp(before):
            raise ValueError('source changed during read')
    if stamp(path.stat()) != stamp(before):
        raise ValueError('source changed after read')
    return path, data


@contextmanager
def _windows_directory_lock(path):
    """Hold each Windows directory without FILE_SHARE_DELETE while using paths."""
    import ctypes
    from ctypes import wintypes
    api = ctypes.WinDLL('kernel32', use_last_error=True)
    create = api.CreateFileW
    create.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID,
                       wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    create.restype = wintypes.HANDLE
    close = api.CloseHandle
    close.argtypes, close.restype = [wintypes.HANDLE], wintypes.BOOL
    attributes = api.GetFileAttributesW
    attributes.argtypes, attributes.restype = [wintypes.LPCWSTR], wintypes.DWORD
    # READ_ATTRIBUTES; READ|WRITE sharing excludes deletion/rename; open the
    # reparse point itself so it can be rejected instead of following it.
    handle = create(str(path), 0x80, 0x3, None, 3, 0x02000000 | 0x00200000, None)
    if handle == ctypes.c_void_p(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        attrs = attributes(str(path))
        if attrs == 0xffffffff or attrs & 0x400 or not attrs & 0x10:
            raise ValueError('output directory is a reparse point or not a directory')
        yield
    finally:
        close(handle)


def _create_directory(path, parent_fd):
    if os.name == 'nt':
        path.mkdir()
    else:
        os.mkdir(path.name, mode=0o700, dir_fd=parent_fd)


@contextmanager
def _bound_output(path):
    """Bind writes to an opened directory, never a repeatedly resolved parent."""
    with ExitStack() as stack:
        if os.name == 'nt':
            for part in reversed(path.parents):
                stack.enter_context(_windows_directory_lock(part))
            _create_directory(path, None)
            stack.enter_context(_windows_directory_lock(path))
            yield None
        else:
            flags = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC
            parent_fd = os.open(path.anchor, flags)
            stack.callback(os.close, parent_fd)
            for part in path.parent.parts[1:]:
                parent_fd = os.open(part, flags, dir_fd=parent_fd)
                stack.callback(os.close, parent_fd)
            _create_directory(path, parent_fd)
            directory_fd = os.open(path.name, flags, dir_fd=parent_fd)
            stack.callback(os.close, directory_fd)
            yield directory_fd


def _write_new(directory, directory_fd, name, data):
    if os.name == 'nt':
        f = (directory / name).open('xb')
    else:
        fd = os.open(name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW | os.O_CLOEXEC,
                     0o600, dir_fd=directory_fd)
        f = os.fdopen(fd, 'wb')
    with f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())


def _read_output(directory, directory_fd, name):
    if os.name == 'nt':
        return (directory / name).read_bytes()
    fd = os.open(name, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC, dir_fd=directory_fd)
    with os.fdopen(fd, 'rb') as f:
        return f.read()


def _check_output_identity(directory, directory_fd):
    checked = _safe_path(directory)
    if os.name != 'nt':
        actual, expected = checked.stat(), os.fstat(directory_fd)
        if (actual.st_dev, actual.st_ino) != (expected.st_dev, expected.st_ino):
            raise ValueError('output directory identity changed')


def build_candidate(vendor_path, ramdisk_path, output, profile='os4-a'):
    selected = _profile(profile)
    vendor_path, vendor = _read_source(vendor_path)
    ramdisk_path, ramdisk = _read_source(ramdisk_path)
    if os.path.samefile(vendor_path, ramdisk_path):
        raise ValueError('provide both distinct source artifacts, not one repeated path')
    output = _safe_path(output, missing_leaf=True)
    if 'original_package' in (x.casefold() for x in output.parts):
        raise ValueError('original ROM asset directories are never output destinations')
    if output.exists():
        raise FileExistsError(output)
    generated = compile_fstabs(vendor, ramdisk, profile=profile)
    source_data = dict(vendor=vendor, ramdisk=ramdisk)
    source_paths = dict(vendor=vendor_path, ramdisk=ramdisk_path)
    manifest = dict(schema=1, purpose=selected['name'] + ' offline mount integration candidate',
                    profile=profile, system_slot=selected['slot'],
                    deployable=False, blocked_gates=list(BLOCKED_GATES),
                    metadata_isolation=('A retains physical metadata; B integration is pending' if profile == 'os4-a'
                                        else 'B targets dedicated physical metadata2; layout/init not yet implemented'),
                    sources={}, artifacts={})
    if profile == 'os4-a':
        manifest['os4_slot'] = 'a'  # Preserve the existing A candidate interface.
    else:
        manifest['blocked_gates'].append('metadata2_physical_layout_and_initialization')
    for role, data in generated.items():
        manifest['sources'][role] = dict(path=str(source_paths[role]),
                                         sha256=_sha(source_data[role]), bytes=len(source_data[role]))
        manifest['artifacts'][role] = dict(file=role + '-fstab.qcom', sha256=_sha(data), bytes=len(data),
                                           validation=verify_fstab(source_data[role], data, profile=profile))
    # Serialize before creating output: a serialization failure cannot leave a
    # seemingly completed manifest. Disk failures may leave incomplete output;
    # consumers must parse and verify all hashes, never just test file existence.
    serialized = io.StringIO()
    json.dump(manifest, serialized, ensure_ascii=False, indent=2)
    manifest_bytes = (serialized.getvalue() + '\n').encode('utf-8')
    with _bound_output(output) as directory_fd:
        _check_output_identity(output, directory_fd)
        for role, data in generated.items():
            _write_new(output, directory_fd, role + '-fstab.qcom', data)
        for role, data in generated.items():
            if _read_output(output, directory_fd, role + '-fstab.qcom') != data:
                raise ValueError('candidate readback failed')
        for role, path in source_paths.items():
            if _read_source(path)[1] != source_data[role]:
                raise ValueError('source changed during candidate generation')
        _check_output_identity(output, directory_fd)
        _write_new(output, directory_fd, 'manifest.json', manifest_bytes)
        if _read_output(output, directory_fd, 'manifest.json') != manifest_bytes:
            raise ValueError('manifest readback failed')
        _check_output_identity(output, directory_fd)
    return manifest


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--vendor-fstab', type=Path, required=True)
    parser.add_argument('--ramdisk-fstab', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--profile', choices=tuple(PROFILES), default='os4-a')
    args = parser.parse_args(argv)
    try:
        manifest = build_candidate(args.vendor_fstab, args.ramdisk_fstab, args.output, profile=args.profile)
    except (OSError, ValueError) as exc:
        parser.exit(1, str(exc) + '\n')
    print(json.dumps(manifest, ensure_ascii=False, indent=2))
    return 2  # Valid offline candidate; Android/device deployment is blocked.


if __name__ == '__main__':
    raise SystemExit(main())
