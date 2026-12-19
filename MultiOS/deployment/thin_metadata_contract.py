# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Bounded contracts over a trusted caller's full upstream thin_dump XML.

This module parses no binary metadata, executes no tools, and opens no devices.
The caller must run pinned upstream thin_check/full thin_dump on the same cold,
immutable export and pass their real receipts. Receipts/expected generations are
consistency inputs, not authentication or proof of hardware quiescence.

Unextended 0.9.0 thin_dump omits recorded metadata-space-map size. Its full XML
can optionally be paired with the local upstream geometry extension's output,
from the same pinned executable and immutable export. Neither grants writes.
"""
import hashlib
import json
import re
from xml.parsers import expat

from .thin_metadata_backup import validate_binding

MAX_DUMP_BYTES = 256 * 1024**2
MAX_MAPPING_RECORDS = 2_000_000
READ_CHUNK = 65536
UINT64_MAX = 2**64 - 1


def _number(value):
    if not isinstance(value, str) or not re.fullmatch('[0-9]{1,20}', value):
        raise ValueError('bounded decimal integer required')
    number = int(value)
    if number > UINT64_MAX:
        raise ValueError('uint64 overflow')
    return number


def _digest(value):
    return isinstance(value, str) and bool(re.fullmatch('[0-9a-f]{64}', value)) and value != '0' * 64


def validate_expected(value):
    """Normalize trusted configuration, without granting it authority."""
    if (not isinstance(value, dict) or set(value) != {'schema', 'binding', 'thin_id', 'data_block_sectors', 'virtual_sectors'}
            or type(value['schema']) is not int or value['schema'] != 1
            or type(value['thin_id']) is not int or not 0 < value['thin_id'] <= 0xffffff
            or type(value['data_block_sectors']) is not int or not 128 <= value['data_block_sectors'] <= 2097152
            or value['data_block_sectors'] % 128
            or type(value['virtual_sectors']) is not int or not 0 < value['virtual_sectors'] <= 2**45
            or value['virtual_sectors'] % value['data_block_sectors']):
        raise ValueError('exact explicit Thin A contract required')
    binding = validate_binding(value['binding'])
    if binding['roles']['data']['sectors512'] % value['data_block_sectors']:
        raise ValueError('physical data role must contain complete chunks')
    return dict(value, binding=binding)


def _tools(value):
    if (not isinstance(value, dict) or set(value) != {'executable_sha256', 'thin_check', 'thin_dump'}
            or not _digest(value['executable_sha256'])):
        raise ValueError('pinned upstream check/full-dump receipts required')
    for name in ('thin_check', 'thin_dump'):
        result = value[name]
        if (not isinstance(result, dict) or set(result) != {'returncode', 'stdout_sha256', 'stderr_sha256'}
                or type(result['returncode']) is not int or result['returncode'] != 0
                or not _digest(result['stdout_sha256']) or not _digest(result['stderr_sha256'])):
            raise ValueError('successful bounded upstream tool receipt required')
    return value


class _Dump:
    def __init__(self, expected):
        self.expected = expected
        self.stack = []
        self.superblock = None
        self.device = None
        self.closed = False
        self.mapped = 0
        self.records = 0
        self.logical_end = 0
        self.physical = []

    def start(self, name, attrs):
        if not self.stack and name == 'superblock' and self.superblock is None and not self.closed:
            required = {'uuid', 'time', 'transaction', 'flags', 'version', 'data_block_size', 'nr_data_blocks'}
            if set(attrs) not in (required, required | {'metadata_snap'}):
                raise ValueError('known complete upstream superblock attributes required')
            if len(attrs['uuid']) > 32 or any(not 32 <= ord(c) <= 126 for c in attrs['uuid']):
                raise ValueError('bounded metadata uuid field required')
            numeric = {key: _number(value) for key, value in attrs.items() if key != 'uuid'}
            config = self.expected
            blocks = config['binding']['roles']['data']['sectors512'] // config['data_block_sectors']
            if (numeric['flags'] or numeric['version'] not in (1, 2) or numeric.get('metadata_snap', 0)
                    or numeric['data_block_size'] != config['data_block_sectors']
                    or numeric['nr_data_blocks'] != blocks):
                raise ValueError('flags/snapshot root or recorded data geometry differs')
            self.superblock = numeric
        elif self.stack == ['superblock'] and name == 'device' and self.device is None:
            required = {'dev_id', 'mapped_blocks', 'transaction', 'creation_time', 'snap_time'}
            if set(attrs) != required:
                raise ValueError('known complete upstream device attributes required')
            numeric = {key: _number(value) for key, value in attrs.items()}
            if (numeric['dev_id'] != self.expected['thin_id']
                    or numeric['mapped_blocks'] > self.expected['virtual_sectors'] // self.expected['data_block_sectors']
                    or numeric['transaction'] > self.superblock['transaction']
                    or numeric['creation_time'] > self.superblock['time']
                    or numeric['snap_time'] > self.superblock['time']):
                raise ValueError('only existing expected LV A and valid device counters allowed')
            self.device = numeric
        elif self.stack == ['superblock', 'device'] and name in ('single_mapping', 'range_mapping'):
            keys = {'single_mapping': {'origin_block', 'data_block', 'time'},
                    'range_mapping': {'origin_begin', 'data_begin', 'length', 'time'}}[name]
            if set(attrs) != keys:
                raise ValueError('known complete mapping attributes required')
            numeric = {key: _number(value) for key, value in attrs.items()}
            logical = numeric['origin_block'] if name == 'single_mapping' else numeric['origin_begin']
            physical = numeric['data_block'] if name == 'single_mapping' else numeric['data_begin']
            length = 1 if name == 'single_mapping' else numeric['length']
            limit = self.expected['virtual_sectors'] // self.expected['data_block_sectors']
            if (not length or logical < self.logical_end or logical >= limit or length > limit - logical
                    or physical >= self.superblock['nr_data_blocks']
                    or length > self.superblock['nr_data_blocks'] - physical
                    or numeric['time'] > self.superblock['time']):
                raise ValueError('mapping overlap, bounds or time invalid')
            self.records += 1
            if self.records > MAX_MAPPING_RECORDS:
                raise ValueError('mapping record bound exceeded')
            self.logical_end = logical + length
            self.mapped += length
            self.physical.append((physical, physical + length))
        else:
            raise ValueError('exactly one superblock/device with ordinary mappings required')
        self.stack.append(name)

    def end(self, name):
        if not self.stack or self.stack.pop() != name:
            raise ValueError('unbalanced upstream XML')
        if name == 'device' and self.mapped != self.device['mapped_blocks']:
            raise ValueError('mapped block count differs from mapping extents')
        if name == 'superblock':
            if self.device is None:
                raise ValueError('expected existing LV A missing')
            self.closed = True

    @staticmethod
    def text(value):
        if value.strip():
            raise ValueError('upstream XML may contain only element/attribute data')

    @staticmethod
    def forbidden(*_):
        raise ValueError('DTD/entities/processing instructions forbidden')


def _geometry(stream, receipt, executable_sha256, metadata_bytes, superblock):
    if (not isinstance(receipt, dict)
            or set(receipt) != {'executable_sha256', 'returncode', 'stdout_sha256', 'stderr_sha256'}
            or receipt['executable_sha256'] != executable_sha256
            or type(receipt['returncode']) is not int or receipt['returncode'] != 0
            or not _digest(receipt['stdout_sha256']) or not _digest(receipt['stderr_sha256'])):
        raise ValueError('successful same pinned geometry tool receipt required')
    body = bytearray()
    while True:
        block = stream.read(min(4097 - len(body), READ_CHUNK))
        if not isinstance(block, bytes):
            raise ValueError('bounded binary geometry JSON required')
        body.extend(block)
        if len(body) > 4096:
            raise ValueError('geometry JSON byte bound exceeded')
        if not block:
            break
    if hashlib.sha256(body).hexdigest() != receipt['stdout_sha256']:
        raise ValueError('geometry output differs from tool receipt')

    def unique(pairs):
        value = {}
        for key, item in pairs:
            if key in value:
                raise ValueError('duplicate geometry JSON key')
            value[key] = item
        return value

    try:
        value = json.loads(body.decode('utf-8'), object_pairs_hook=unique)
    except (UnicodeError, json.JSONDecodeError) as error:
        raise ValueError('malformed upstream geometry JSON') from error
    keys = {'schema', 'metadata_block_sectors', 'metadata_file_blocks',
            'superblock_metadata_blocks', 'metadata_space_map_blocks', 'data_space_map_blocks',
            'transaction', 'data_block_sectors', 'version', 'flags', 'metadata_snap',
            'compat_flags', 'compat_ro_flags', 'incompat_flags'}
    if (not isinstance(value, dict) or set(value) != keys
            or any(type(item) is not int or not 0 <= item <= UINT64_MAX for item in value.values())):
        raise ValueError('exact bounded integer geometry record required')
    blocks = metadata_bytes // 4096
    if (metadata_bytes % 4096 or value['schema'] != 1 or value['metadata_block_sectors'] != 8
            or any(value[key] != blocks for key in
                   ('metadata_file_blocks', 'superblock_metadata_blocks', 'metadata_space_map_blocks'))
            or value['data_space_map_blocks'] != superblock['nr_data_blocks']
            or value['transaction'] != superblock['transaction']
            or value['data_block_sectors'] != superblock['data_block_size']
            or value['version'] != superblock['version']
            or any(value[key] for key in ('flags', 'metadata_snap', 'compat_flags',
                                         'compat_ro_flags', 'incompat_flags'))):
        raise ValueError('recorded geometry/transaction/features differ from complete export')
    return value, hashlib.sha256(body).hexdigest()


def validate_dump(stream, expected, *, metadata_bytes, tools,
                  geometry_stream=None, geometry_receipt=None):
    """Check full XML stream and exact tool-output digest, without side effects.

    Full upstream dumps exceeding 256MiB or two million extent records are
    refused. Extents are never expanded per chunk; runtime is O(XML bytes +
    extent_count log extent_count), bounded memory O(extent_count).
    """
    config = validate_expected(expected)
    evidence = _tools(tools)
    if (geometry_stream is None) != (geometry_receipt is None):
        raise ValueError('geometry output and receipt must be supplied together')
    if (type(metadata_bytes) is not int
            or metadata_bytes != config['binding']['roles']['metadata']['sectors512'] * 512):
        raise ValueError('complete exact metadata export bytes required')
    state = _Dump(config)
    parser = expat.ParserCreate('UTF-8')
    parser.StartElementHandler = state.start
    parser.EndElementHandler = state.end
    parser.CharacterDataHandler = state.text
    parser.StartDoctypeDeclHandler = state.forbidden
    parser.EntityDeclHandler = state.forbidden
    parser.ExternalEntityRefHandler = state.forbidden
    parser.ProcessingInstructionHandler = state.forbidden
    digest = hashlib.sha256(); used = 0
    try:
        while True:
            block = stream.read(READ_CHUNK)
            if not isinstance(block, bytes) or len(block) > READ_CHUNK:
                raise ValueError('bounded binary XML stream required')
            if not block:
                break
            used += len(block)
            if used > MAX_DUMP_BYTES:
                raise ValueError('full dump byte bound exceeded')
            digest.update(block)
            parser.Parse(block, False)
        parser.Parse(b'', True)
    except expat.ExpatError as error:
        raise ValueError('malformed upstream XML') from error
    if not state.closed or state.stack or digest.hexdigest() != evidence['thin_dump']['stdout_sha256']:
        raise ValueError('incomplete dump or output digest differs from tool receipt')
    state.physical.sort()
    if any(left[1] > right[0] for left, right in zip(state.physical, state.physical[1:])):
        raise ValueError('shared or overlapping physical mappings forbidden')
    result = dict(schema=1, dump_contract_verified=True,
                binding=config['binding'], profile_sha256=config['binding']['profile_sha256'],
                executable_sha256=evidence['executable_sha256'], dump_sha256=digest.hexdigest(),
                dump_bytes=used, thin_id=config['thin_id'], mapping_records=state.records,
                mapped_blocks=state.mapped, nr_data_blocks=state.superblock['nr_data_blocks'],
                data_block_sectors=config['data_block_sectors'], virtual_sectors=config['virtual_sectors'],
                transaction=state.superblock['transaction'], held_metadata_root=0,
                metadata_export_bytes=metadata_bytes, recorded_metadata_geometry_verified=False,
                blockers=['recorded_metadata_space_map_size_not_exposed_by_thin_dump',
                          'trusted_cold_export_and_maintenance_holder_required',
                          'capacity_and_FBE_gates_required'],
                activation_authorized=False, startup_ready=False, device_write_allowed=False)
    if geometry_stream is not None:
        value, body_sha256 = _geometry(geometry_stream, geometry_receipt,
                                      evidence['executable_sha256'], metadata_bytes, state.superblock)
        result.update(recorded_metadata_geometry_verified=True,
                      recorded_metadata_blocks=value['metadata_space_map_blocks'],
                      geometry_sha256=body_sha256)
        result['blockers'].remove('recorded_metadata_space_map_size_not_exposed_by_thin_dump')
    return result
