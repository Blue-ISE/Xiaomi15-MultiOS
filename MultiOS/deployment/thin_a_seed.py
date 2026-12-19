# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""First-install empty Thin A metadata via pinned upstream thin_restore.

Creates only a new ordinary-file artifact directory. Never accepts an existing
metadata destination, opens a block device, or initializes a running Pool.
The existing dump/geometry contract is reused without a second binary parser.
"""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path

from .maintenance import write_all
from .planner import _regular_stream, safe_path
from .thin_metadata_backup import (PinnedTools, PublicationUncertain, _directory,
                                   _hash_fd, _run_tool)
from .thin_metadata_contract import validate_dump, validate_expected
from .transaction import canonical, sha


def build_seed(output, expected, tools):
    """Generate an empty ID1; mapping/data creation remains installer-only.

    The binding is configuration/provenance supplied by the caller. This
    builder does not attest to current hardware, a cold data generation, or
    capacity protection. The artifact must never replace a nonempty Pool.
    Kernel default zeroing must stay enabled when fresh chunks are allocated.
    """
    config = validate_expected(expected)
    metadata_bytes = config['binding']['roles']['metadata']['sectors512'] * 512
    data_sectors = config['binding']['roles']['data']['sectors512']
    if (config['thin_id'] != 1 or metadata_bytes % 4096
            or config['virtual_sectors'] > data_sectors):
        raise ValueError('initial single ID1, exact metadata blocks and explicit A capacity within Pool required')
    if os.name != 'posix' or not Path('/proc/self/fd').is_dir():
        raise OSError('Linux FD execution and directory fsync required')
    output = Path(output).absolute()
    if output.exists() or output.is_symlink():
        raise FileExistsError(output)
    safe_path(output.parent, output.name)
    tool_path = Path(tools.path).absolute()
    safe_path(tool_path.parent, tool_path.name)
    # Authenticate before creating output; execute that same open file.
    with _regular_stream(tool_path, tool_path.parent) as (tool, info):
        if (info.st_nlink != 1 or len(tools.sha256) != 64
                or hashlib.file_digest(tool, 'sha256').hexdigest() != tools.sha256):
            raise ValueError('pinned single-link upstream executable required')
        source = (f'<superblock uuid="" time="0" transaction="0" data_block_size="{config["data_block_sectors"]}" '
                  f'nr_data_blocks="{data_sectors // config["data_block_sectors"]}">'
                  '<device dev_id="1" mapped_blocks="0" transaction="0" creation_time="0" snap_time="0">'
                  '</device></superblock>\n').encode('ascii')
        output.mkdir(mode=0o700)  # No existing directory can be reused.
        with _directory(output.parent) as parent:
            os.fsync(parent)
        with _directory(output) as directory:
            def new_file(name, body):
                fd = os.open(name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_CLOEXEC | os.O_NOFOLLOW,
                             0o600, dir_fd=directory)
                try:
                    write_all(fd, body); os.fsync(fd)
                finally:
                    os.close(fd)

            new_file('source.xml', source)
            metadata = os.open('metadata.raw', os.O_RDWR | os.O_CREAT | os.O_EXCL | os.O_CLOEXEC | os.O_NOFOLLOW,
                               0o600, dir_fd=directory)
            commands = []
            def run(name, flags):
                code, stdout, stderr = _run_tool(name, flags, tool.fileno(), metadata)
                result = dict(returncode=code, stdout_sha256=sha(stdout), stderr_sha256=sha(stderr))
                commands.append(dict(command=name, arguments=flags, **result))
                new_file(str(len(commands))+'-'+name+'.stdout', stdout)
                new_file(str(len(commands))+'-'+name+'.stderr', stderr)
                if code:
                    raise ValueError(name+' failed; preserve incomplete artifact directory: '+stderr.decode(errors='replace')[:1000])
                return stdout, result
            try:
                os.ftruncate(metadata, metadata_bytes)
                run('thin_restore', ['-i', str(output/'source.xml'), '-o'])
                os.fsync(metadata)
                before = _hash_fd(metadata)
                _, check = run('thin_check', [])
                xml, dump = run('thin_dump', [])
                geometry, geo = run('thin_dump', ['-f', 'multios_geometry'])
                contract = validate_dump(io.BytesIO(xml), config, metadata_bytes=metadata_bytes,
                    tools=dict(executable_sha256=tools.sha256, thin_check=check, thin_dump=dump),
                    geometry_stream=io.BytesIO(geometry),
                    geometry_receipt=dict(executable_sha256=tools.sha256, **geo))
                if contract['mapped_blocks'] or contract['mapping_records'] or contract['transaction']:
                    raise ValueError('new initial metadata must have no mappings or transactions')
                if _hash_fd(metadata) != before or (output/'source.xml').read_bytes() != source:
                    raise ValueError('seed or source XML changed while inspecting')
                tool.seek(0)
                if hashlib.file_digest(tool, 'sha256').hexdigest() != tools.sha256:
                    raise ValueError('upstream executable changed during generation')
                record = dict(schema=1, kind='first-install-empty-thin-a-metadata',
                    expected=config, metadata=before, contract=contract, commands=commands,
                    executable_sha256=tools.sha256, source_xml_sha256=sha(source),
                    pool_default_zeroing_required=True, replaces_existing_pool_allowed=False,
                    deployable=False, device_write_allowed=False,
                    blockers=['trusted physical layout and maintenance installer',
                              'runtime capacity protection and Android FBE acceptance',
                              'separate device write authorization'])
                new_file('manifest.json', canonical(record)+b'\n')
                if json.loads((output/'manifest.json').read_bytes()) != record:
                    raise ValueError('seed manifest readback differs')
                try:
                    os.fsync(directory)
                except OSError as error:
                    raise PublicationUncertain('seed', output) from error
            finally:
                os.close(metadata)
    return record


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--expected', type=Path, required=True)
    parser.add_argument('--tool', type=Path, required=True)
    parser.add_argument('--tool-sha256', required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    from .__main__ import unique_object
    config = json.loads(args.expected.read_text(), object_pairs_hook=unique_object)
    result = build_seed(args.output, config, PinnedTools(args.tool, args.tool_sha256))
    print(json.dumps(result, ensure_ascii=False, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
