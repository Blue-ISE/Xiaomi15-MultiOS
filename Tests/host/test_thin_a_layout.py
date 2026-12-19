# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Offline GPT proposal tests; never a device path or deployment executor."""
import hashlib
import importlib
import json
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import unittest

from p21_gpt_fixtures import fixture, sync_tables

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
try:
    layout = importlib.import_module('MultiOS.deployment.thin_a_layout')
except ModuleNotFoundError:
    layout = None


class ThinLayoutTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if layout is not None:
            cls.native = layout.NativeGPT(shutil.which('gcc') or shutil.which('cc'))

    @classmethod
    def tearDownClass(cls):
        if layout is not None:
            cls.native.close()

    def setUp(self):
        self.assertIsNotNone(layout, 'Thin A offline layout generator is missing')
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        f = fixture()
        f['entries'][2*128+56:3*128] = 'super'.encode('utf-16le').ljust(72, b'\0')
        f['entries'][3*128+56:4*128] = 'userdata'.encode('utf-16le').ljust(72, b'\0')
        struct.pack_into('<Q', f['entries'], 3*128+40, 65530)
        sync_tables(f)
        self.f = f
        self.stable = '/sys/devices/platform/soc/1d84000.ufshc/host0/target0:0:0/0:0:0:0'
        (self.root/'gpt').mkdir()
        self.write_fixture()
        self.cap = dict(super_bytes=32*1024**2, super_gap_bytes=1024**2,
                        pool_data_bytes=16*1024**2, thin_metadata_bytes=1024**2,
                        backup_bytes=1024**2, metadata2_bytes=1024**2,
                        tail_reserve_bytes=1024**2)

    def write_fixture(self):
        f = self.f
        head = bytearray(1024**2); tail = bytearray(1024**2)
        head[:4096] = f['mbr']; head[4096:8192] = f['primary']
        head[8192:8192+len(f['entries'])] = f['entries']
        table_at = struct.unpack_from('<Q', f['backup'], 72)[0]*4096
        tail[table_at-(f['disk_bytes']-len(tail)):table_at-(f['disk_bytes']-len(tail))+len(f['entries'])] = f['entries']
        tail[-4096:] = f['backup']
        (self.root/'gpt/sda-primary-window.bin').write_bytes(head)
        (self.root/'gpt/sda-secondary-window.bin').write_bytes(tail)
        (self.root/'geometry.json').write_text(json.dumps({'sda':dict(bytes=f['disk_bytes'], logical_block_bytes=4096, device_path=self.stable)}))
        (self.root/'ufs.stdout').write_bytes(('DISK:/sys/class/block/sdf\n'+self.stable+'\n8:80\n'+str(f['disk_bytes']//512)+'\n4096\nt10.vendor\\0serial\\0\n').encode())
        self.hashes = {p:hashlib.sha256((self.root/p).read_bytes()).hexdigest() for p in ('geometry.json','gpt/sda-primary-window.bin','gpt/sda-secondary-window.bin','ufs.stdout')}

    def source(self):
        return layout.load_snapshot(self.root, self.stable, 'ufs.stdout', self.hashes, self.native)

    def test_preserves_unrelated_raw_entries_and_b_is_reserve_only(self):
        source = self.source()
        result = layout.propose(source, self.cap, self.native)
        self.assertFalse(result['deployable'])
        self.assertEqual(result['thin_volumes_to_create'], ['A'])
        self.assertEqual(result['identity']['wwid_hex'], b't10.vendor\\0serial\\0'.hex())
        self.assertEqual(result['identity']['canonical_wwid'], 't10.vendor\\0serial\\0')
        self.assertEqual(result['identity']['lun'], 0)
        table = bytes.fromhex(result['proposed_table_hex'])
        self.assertEqual(table[:3*128], bytes(self.f['entries'][:3*128]))
        self.assertEqual(result['preserved_entry_indices'][:3], [0, 1, 2])
        roles = result['roles']
        self.assertEqual(set(roles), {'pool_data','thin_metadata','backup','metadata2'})
        ranges = sorted((v['start_bytes'], v['start_bytes']+v['bytes']) for v in roles.values())
        self.assertTrue(all(a[1] <= b[0] for a,b in zip(ranges,ranges[1:])))
        self.assertTrue(result['lp_plan_required'])
        self.assertIsNone(result['lv_a_virtual_bytes'])
        self.assertTrue(result['lv_capacity_policy_required'])

    def test_zero_local_backup_gives_its_space_to_pool_without_a_backup_entry(self):
        cap=dict(self.cap,backup_bytes=0,pool_data_bytes=17*1024**2)
        result=layout.propose(self.source(),cap,self.native)
        self.assertEqual(set(result['roles']),{'pool_data','thin_metadata','metadata2'})
        self.assertEqual(result['backup_policy'],'external-computer')
        self.assertEqual(result['lv_a_virtual_bytes'],17825792)
        self.assertEqual(result['future_b']['lv_virtual_bytes'],17825792)
        self.assertEqual(result['android_available_space_policy'],'physical-pool-free')
        self.assertNotIn('multios_backup'.encode('utf-16le'),bytes.fromhex(result['proposed_table_hex']))
        self.assertEqual(result['unused_tail_bytes'],layout.propose(self.source(),self.cap,self.native)['unused_tail_bytes'])

    def test_capacity_inputs_required_exact_aligned_and_bounded(self):
        source = self.source()
        for key in self.cap:
            for value in (None, True, -4096, 1, 2**64):
                cap = dict(self.cap); cap[key] = value
                with self.subTest(key=key,value=value), self.assertRaises(ValueError):
                    layout.propose(source,cap,self.native)
        cap = dict(self.cap); del cap['backup_bytes']
        with self.assertRaises(ValueError): layout.propose(source,cap,self.native)
        cap = dict(self.cap); cap['pool_data_bytes'] = 256*1024**2
        with self.assertRaises(ValueError): layout.propose(source,cap,self.native)
        cap = dict(self.cap); cap['super_bytes'] = 4096
        with self.assertRaisesRegex(ValueError,'shrinking'): layout.propose(source,cap,self.native)

    def test_snapshot_hash_identity_and_native_crc_are_required(self):
        old = self.hashes.copy(); self.hashes['geometry.json'] = '0'*64
        with self.assertRaises(ValueError): self.source()
        self.hashes = old
        (self.root/'ufs.stdout').write_bytes((self.root/'ufs.stdout').read_bytes().replace(b'4096',b'0512'))
        self.hashes['ufs.stdout'] = hashlib.sha256((self.root/'ufs.stdout').read_bytes()).hexdigest()
        with self.assertRaises(ValueError): self.source()
        self.write_fixture()
        p = self.root/'gpt/sda-primary-window.bin'; raw=bytearray(p.read_bytes()); raw[4096+56] ^= 1; p.write_bytes(raw)
        self.hashes['gpt/sda-primary-window.bin'] = hashlib.sha256(raw).hexdigest()
        with self.assertRaisesRegex(ValueError,'CRC'): self.source()

    def test_super_growth_preserves_guid_attributes_and_requires_lp_plan(self):
        original = bytes(self.f['entries'][2*128:3*128])
        cap = dict(self.cap); cap['super_bytes'] += 1024**2
        result = layout.propose(self.source(),cap,self.native)
        entry = bytes.fromhex(result['proposed_table_hex'])[2*128:3*128]
        self.assertEqual(entry[:40],original[:40])
        self.assertEqual(entry[48:],original[48:])
        self.assertEqual(result['super']['end_lba'],result['super']['original_end_lba']+256)
        self.assertTrue(result['lp_plan_required'])
        self.assertNotIn(2,result['preserved_entry_indices'])

    def test_existing_reserved_name_and_actual_nul_identity_rejected(self):
        self.f['entries'][56:128] = 'metadata2'.encode('utf-16le').ljust(72,b'\0')
        sync_tables(self.f); self.write_fixture()
        with self.assertRaisesRegex(ValueError,'occupied'):
            layout.propose(self.source(),self.cap,self.native)
        raw=(self.root/'ufs.stdout').read_bytes().replace(b'\\0',b'\0')
        (self.root/'ufs.stdout').write_bytes(raw)
        self.hashes['ufs.stdout']=hashlib.sha256(raw).hexdigest()
        with self.assertRaisesRegex(ValueError,'WWID'): self.source()

    def test_recorded_remote_status_must_be_zero(self):
        p=self.root/'ufs.stdout'; original=p.read_bytes()
        p.write_bytes(original+b'\n__P16_RC:0\n')
        self.hashes['ufs.stdout']=hashlib.sha256(p.read_bytes()).hexdigest()
        self.assertEqual(self.source().identity['lun'],0)
        p.write_bytes(original+b'\n__P16_RC:1\n')
        self.hashes['ufs.stdout']=hashlib.sha256(p.read_bytes()).hexdigest()
        with self.assertRaisesRegex(ValueError,'remote'): self.source()

    def test_vendor_null_type_tail_entry_is_preserved_exactly(self):
        raw=struct.pack('<16s16sQQQ72s',bytes(16),bytes(range(16)),65000,65530,
                        0x1000000000000000,'last_parti'.encode('utf-16le'))
        self.f['entries'][81*128:82*128]=raw
        sync_tables(self.f);self.write_fixture()
        result=layout.propose(self.source(),self.cap,self.native)
        table=bytes.fromhex(result['proposed_table_hex'])
        self.assertEqual(table[81*128:82*128],raw)
        self.assertIn(81,result['preserved_entry_indices'])

    def test_refuses_existing_occupant_and_dirty_unused_slots(self):
        original = bytes(self.f['entries'])
        # An unrelated partition after userdata forbids treating the tail as free.
        self.f['entries'][4*128:5*128] = original[:128]
        self.f['entries'][4*128+16] ^= 0x55
        struct.pack_into('<QQ',self.f['entries'],4*128+32,65530,65530)
        struct.pack_into('<Q',self.f['entries'],3*128+40,65529)
        sync_tables(self.f); self.write_fixture()
        with self.assertRaises(ValueError): layout.propose(self.source(),self.cap,self.native)
        self.f['entries'][:] = original
        for i in range(4,128): self.f['entries'][i*128+16] = 1
        sync_tables(self.f); self.write_fixture()
        with self.assertRaisesRegex(ValueError,'unused'): layout.propose(self.source(),self.cap,self.native)


if __name__ == '__main__': unittest.main()
