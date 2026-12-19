# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Bounded upstream XML contracts; ordinary files only, no hardware writes."""
import hashlib
import io
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest import mock

from MultiOS.deployment import thin_metadata_contract as contract
from MultiOS.deployment import thin_metadata_backup as backup
from test_thin_metadata_backup import binding


XML = (b'<superblock uuid="" time="4" transaction="8" flags="0" version="1" '
       b'data_block_size="128" nr_data_blocks="1024">'
       b'<device dev_id="1" mapped_blocks="5" transaction="8" creation_time="0" snap_time="0">'
       b'<range_mapping origin_begin="0" data_begin="7" length="4" time="1"/>'
       b'<single_mapping origin_block="20" data_block="100" time="3"/>'
       b'</device></superblock>')


def expected():
    return dict(schema=1, binding=binding(), thin_id=1, data_block_sectors=128,
                virtual_sectors=1024 * 128)


def receipt(body):
    digest = lambda data: hashlib.sha256(data).hexdigest()
    return dict(executable_sha256='c' * 64,
                thin_check=dict(returncode=0, stdout_sha256=digest(b''), stderr_sha256=digest(b'')),
                thin_dump=dict(returncode=0, stdout_sha256=digest(body), stderr_sha256=digest(b'')))


class ContractTests(unittest.TestCase):
    def check(self, body=XML, config=None, evidence=None, metadata_bytes=4 * 1024**2):
        return contract.validate_dump(io.BytesIO(body), expected() if config is None else config,
                                      metadata_bytes=metadata_bytes,
                                      tools=receipt(body) if evidence is None else evidence)

    def test_sparse_mapping_and_geometry_bind_without_claiming_metadata_scale(self):
        result = self.check()
        self.assertEqual(result['mapped_blocks'], 5)
        self.assertEqual(result['nr_data_blocks'], 1024)
        self.assertFalse(result['recorded_metadata_geometry_verified'])
        self.assertFalse(result['activation_authorized'])
        self.assertFalse(result['startup_ready'])
        self.assertEqual(result['profile_sha256'], 'a' * 64)
        self.assertEqual(result['dump_sha256'], hashlib.sha256(XML).hexdigest())
        empty = XML[:XML.index(b'<device')] + XML[XML.index(b'<device'):XML.index(b'>', XML.index(b'<device'))+1].replace(b'mapped_blocks="5"', b'mapped_blocks="0"') + b'</device></superblock>'
        self.assertEqual(self.check(empty)['mapped_blocks'], 0)

    def test_hidden_ids_snapshot_roots_and_shared_mappings_refused(self):
        for body in (
            XML.replace(b'</superblock>', b'<device dev_id="2" mapped_blocks="0" transaction="8" creation_time="0" snap_time="0"/></superblock>'),
            XML.replace(b'dev_id="1"', b'dev_id="2"'),
            XML.replace(b'flags="0"', b'flags="1"'),
            XML.replace(b'flags="0"', b'metadata_snap="3" flags="0"'),
            XML.replace(b'data_block="100"', b'data_block="8"'),
            XML.replace(b'origin_block="20"', b'origin_block="3"'),
        ):
            with self.subTest(body=body), self.assertRaises(ValueError): self.check(body)

    def test_mapping_extents_counts_time_and_unknown_xml_refused(self):
        for body in (
            XML.replace(b'origin_block="20"', b'origin_block="1024"'),
            XML.replace(b'data_block="100"', b'data_block="1024"'),
            XML.replace(b'length="4"', b'length="0"'),
            XML.replace(b'mapped_blocks="5"', b'mapped_blocks="6"'),
            XML.replace(b'time="3"', b'time="5"'),
            XML.replace(b'transaction="8" creation', b'transaction="9" creation'),
            XML.replace(b'<single_mapping', b'<unknown'),
            XML.replace(b'time="3"', b'time="3" unknown="1"'),
            XML.replace(b'</device>', b'text</device>'),
            XML.replace(b'</device>', b'<device/></device>'),
            XML.replace(b'</superblock>', b'</superblock><superblock/>'),
        ):
            with self.subTest(body=body), self.assertRaises(ValueError): self.check(body)

    def test_expected_identity_and_geometry_are_exact_and_explicit(self):
        for mutate in (
            lambda c: c.update(thin_id=True),
            lambda c: c.update(data_block_sectors=256),
            lambda c: c.update(virtual_sectors=128 * 19),
            lambda c: c.update(virtual_sectors=129),
            lambda c: c.update(extra=True),
            lambda c: c['binding']['roles']['data'].update(sectors512=131080),
            lambda c: c['binding']['disk'].update(wwid='bad\0id'),
        ):
            value = expected(); mutate(value)
            with self.subTest(value=value), self.assertRaises(ValueError): self.check(config=value)
        with self.assertRaises(ValueError): self.check(metadata_bytes=4 * 1024**2 - 4096)
        with self.assertRaises(ValueError): self.check(config={})

    def test_failed_tools_and_digest_mismatch_do_not_pass_structural_checks(self):
        for mutate in (
            lambda r: r['thin_check'].update(returncode=1),
            lambda r: r['thin_dump'].update(returncode=1),
            lambda r: r['thin_dump'].update(returncode=True),
            lambda r: r['thin_dump'].update(stdout_sha256='d' * 64),
            lambda r: r.update(executable_sha256='0' * 64),
            lambda r: r['thin_check'].pop('stderr_sha256'),
        ):
            value = receipt(XML); mutate(value)
            with self.subTest(value=value), self.assertRaises(ValueError): self.check(evidence=value)

    def test_dtd_entities_and_unbounded_lexemes_are_refused(self):
        for prefix in (
            b'<!DOCTYPE superblock [<!ENTITY e "abc">]>',
            b'<!DOCTYPE superblock SYSTEM "file:///etc/passwd">',
        ):
            with self.subTest(prefix=prefix), self.assertRaises(ValueError): self.check(prefix + XML)
        body = XML.replace(b'origin_block="20"', b'origin_block="' + b'9' * 1000 + b'"')
        with self.assertRaises(ValueError): self.check(body)

    def test_resource_bounds_truncation_and_nonbinary_streams_stop(self):
        with mock.patch.object(contract, 'MAX_DUMP_BYTES', len(XML) - 1):
            with self.assertRaisesRegex(ValueError, 'byte bound'): self.check()
        with mock.patch.object(contract, 'MAX_MAPPING_RECORDS', 1):
            with self.assertRaisesRegex(ValueError, 'record bound'): self.check()
        with self.assertRaises(ValueError): self.check(XML[:-4])
        with self.assertRaises(ValueError): self.check(evidence={})
        with self.assertRaises(ValueError):
            contract.validate_dump(io.StringIO(XML.decode()), expected(), metadata_bytes=4 * 1024**2, tools=receipt(XML))

    def test_large_ranges_do_not_expand_per_block(self):
        config = expected(); count = 2**30
        config['binding']['disk']['bytes'] = 2**48
        config['binding']['roles']['data']['sectors512'] = count * 128
        config['binding']['roles']['backup']['start512'] = config['binding']['roles']['data']['start512'] + count * 128
        config['virtual_sectors'] = count * 128
        body = (f'<superblock uuid="" time="0" transaction="1" flags="0" version="1" data_block_size="128" nr_data_blocks="{count}">'
                f'<device dev_id="1" mapped_blocks="{count}" transaction="1" creation_time="0" snap_time="0">'
                f'<range_mapping origin_begin="0" data_begin="0" length="{count}" time="0"/>'
                '</device></superblock>').encode()
        self.assertEqual(self.check(body, config=config)['mapped_blocks'], count)


@unittest.skipUnless(os.name == 'posix' and Path('/usr/sbin/pdata_tools').is_file(),
                     'existing Linux thin-provisioning-tools required')
class RealToolsTests(unittest.TestCase):
    def test_real_sparse_restore_check_dump_and_corrupted_dump_receipt(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary); metadata = root / 'metadata.raw'; xml = root / 'source.xml'
            metadata.write_bytes(bytes(4 * 1024**2)); xml.write_bytes(XML)
            run = subprocess.run(['/usr/sbin/thin_restore', '-i', str(xml), '-o', str(metadata)], capture_output=True)
            self.assertEqual(run.returncode, 0, run.stderr)
            executable = Path('/usr/sbin/pdata_tools')
            pinned = backup.PinnedTools(executable, hashlib.sha256(executable.read_bytes()).hexdigest())
            with metadata.open('rb') as data, executable.open('rb') as tool:
                evidence = pinned.inspect(data.fileno())
                code, body, error = backup._run_tool('thin_dump', [], tool.fileno(), data.fileno())
            evidence['thin_dump'] = dict(returncode=code, stdout_sha256=hashlib.sha256(body).hexdigest(),
                                         stderr_sha256=hashlib.sha256(error).hexdigest())
            evidence.pop('superblock')
            result = contract.validate_dump(io.BytesIO(body), expected(), metadata_bytes=metadata.stat().st_size, tools=evidence)
            self.assertEqual(result['mapped_blocks'], 5)
            self.assertFalse(result['recorded_metadata_geometry_verified'])
            with self.assertRaises(ValueError):
                contract.validate_dump(io.BytesIO(body + b' '), expected(), metadata_bytes=metadata.stat().st_size, tools=evidence)


if __name__ == '__main__': unittest.main()
