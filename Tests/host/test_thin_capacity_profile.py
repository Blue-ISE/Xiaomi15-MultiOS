# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Necessary geometry admission from the reviewed single-A metadata bound.

No kernel/seed provenance or runtime capacity success is simulated here.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from Tests.host.test_production_activation import profile,encode
ROOT=Path(__file__).resolve().parents[2]

def geometry(n,p,m=1024,chunk=128):
    values=profile();values.update(chunk_sectors=chunk,sectors_a=n*chunk,
        metadata_sectors512=m*8,data_sectors512=p*chunk)
    values['data_start512']=values['metadata_start512']+values['metadata_sectors512']
    values['backup_start512']=values['data_start512']+values['data_sectors512']
    values['disk_bytes']=(values['backup_start512']+values['backup_sectors512']+2048)*512
    return values

@unittest.skipUnless(os.name=='posix' and shutil.which('cc'),'Linux C build required')
class CapacityProfileTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp=tempfile.TemporaryDirectory();cls.binary=Path(cls.temp.name)/'profile'
        native=ROOT/'MultiOS/storage/native'
        result=subprocess.run(['cc','-std=c11','-O2','-Wall','-Wextra','-Werror','-I',str(native),
            str(ROOT/'MultiOS/startup/native/profile_verify.c'),str(native/'production_profile.c'),
            str(native/'txn_hash.c'),'-o',str(cls.binary)],capture_output=True,text=True)
        if result.returncode:raise AssertionError(result.stderr)
    @classmethod
    def tearDownClass(cls):cls.temp.cleanup()
    def parse(self,value):return subprocess.run([str(self.binary)],input=encode(value),capture_output=True)
    def test_reserve_boundary_is_inclusive_and_next_tree_node_is_refused(self):
        # P10000 -> B1, M1024 -> C1/Q102. T(7560,84)=92, S102.
        self.assertEqual(self.parse(geometry(7560,10000)).returncode,0)
        run=self.parse(geometry(7644,10000)) # T=93, S103 > Q102.
        self.assertNotEqual(run.returncode,0,'mapping records alone cannot admit an unsafe metadata geometry')
        self.assertIn(b'metadata capacity bound',run.stderr)
    def test_440_gib_one_mib_chunk_fits_32_mib_reserve(self):
        # N=P=450560, M262144: S5480, Q8192; A remains the full Pool.
        value=geometry(450560,450560,m=262144,chunk=2048)
        value['schema']=2
        for name in list(value):
            if name.startswith('backup_'):del value[name]
        run=self.parse(value)
        self.assertEqual(run.returncode,0,run.stderr)
    def test_fixed_8192_reserve_boundary_is_inclusive(self):
        # Full conservative tree cost, not an average leaf packing estimate.
        self.assertEqual(self.parse(geometry(674435,674435,m=262144)).returncode,0)
        run=self.parse(geometry(674436,674436,m=262144))
        self.assertNotEqual(run.returncode,0)
        self.assertIn(b'metadata capacity bound',run.stderr)
    def test_more_metadata_cannot_hide_fixed_8192_reserve_cap(self):
        run=self.parse(geometry(700000,700000,m=262144))
        self.assertNotEqual(run.returncode,0)
        self.assertIn(b'metadata capacity bound',run.stderr)
    def test_metadata_index_single_block_boundary_is_enforced(self):
        self.assertEqual(self.parse(geometry(1024,2048,m=255*16320)).returncode,0)
        run=self.parse(geometry(1024,2048,m=255*16320+1))
        self.assertNotEqual(run.returncode,0)
        self.assertIn(b'metadata capacity bound',run.stderr)
    def test_data_bitmap_population_counts_physical_pool_even_when_a_is_small(self):
        # Large P needs >8192 bitmap blocks regardless of the small LV A.
        run=self.parse(geometry(1024,140000000,m=262144))
        self.assertNotEqual(run.returncode,0)
        self.assertIn(b'metadata capacity bound',run.stderr)
    def test_supported_example_and_larger_chunk_keep_explicit_a_quota(self):
        for value in (geometry(262144,262144,m=65536),geometry(262144,262144,m=65536,chunk=2048)):
            with self.subTest(chunk=value['chunk_sectors']):
                run=self.parse(value);self.assertEqual(run.returncode,0,run.stderr)
    def test_cold_record_limit_is_still_checked_before_capacity_bound(self):
        run=self.parse(geometry(2000001,2000001,m=65536))
        self.assertNotEqual(run.returncode,0)
        self.assertIn(b'cold mapping budget',run.stderr)
if __name__=='__main__':unittest.main()
