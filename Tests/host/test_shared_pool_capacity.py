# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Real native capacity arithmetic; no device mutations or invented collector."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
NATIVE = ROOT / 'MultiOS/storage/native'


CC = shutil.which('cc') or shutil.which('gcc')


@unittest.skipUnless(CC, 'C compiler required')
class SharedPoolCapacityTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.work.cleanup)
        cls.probe = Path(cls.work.name) / ('capacity.exe' if os.name == 'nt' else 'capacity')

    def run_case(self, case):
        self.assertTrue((NATIVE / 'shared_capacity.c').exists(), 'shared capacity evaluator missing')
        if not self.probe.exists():
            p = subprocess.run([CC, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                                '-I', str(NATIVE), str(ROOT/'Tests/host/shared_capacity_probe.c'),
                                str(NATIVE/'shared_capacity.c'),
                                str(ROOT/'MultiOS/recovery/native/thin_profile.c'),
                                '-o', str(self.probe)], capture_output=True, text=True)
            self.assertEqual(p.returncode, 0, p.stdout+p.stderr)
        p = subprocess.run([str(self.probe), case], capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stdout+p.stderr)
        return json.loads(p.stdout)

    def test_physical_and_metadata_units_and_explicit_reserve(self):
        r = self.run_case('normal')
        self.assertEqual(r['rc'], 0)
        self.assertEqual(r['pool_free_bytes'], 80 * 1048576)
        self.assertEqual(r['metadata_free_bytes'], (16384 - 2000) * 4096)
        self.assertEqual(r['report_upper_bound_bytes'], 72 * 1048576)

    def test_filesystem_can_be_the_lower_limit(self):
        self.assertEqual(self.run_case('fs-lower')['report_upper_bound_bytes'], 3 * 4096)

    def test_each_reserve_component_is_rounded_up_to_a_chunk(self):
        r = self.run_case('rounding')
        self.assertEqual(r['rc'], 0)
        self.assertEqual(r['report_upper_bound_bytes'], 77 * 1048576)

    def test_selected_slot_is_bound_to_admitted_id_set(self):
        self.assertEqual(self.run_case('slot-b')['rc'], 0)
        for case in ('unknown-id', 'duplicate-id', 'missing-id', 'selected-id', 'pool-identity'):
            with self.subTest(case=case):
                self.assertNotEqual(self.run_case(case)['rc'], 0)

    def test_no_reserve_size_is_silently_invented(self):
        for case in ('zero-reserve', 'reserve-too-large', 'reserve-overflow'):
            with self.subTest(case=case):
                self.assertNotEqual(self.run_case(case)['rc'], 0)

    def test_unhealthy_status_has_zero_reportable_capacity(self):
        for case in ('ro', 'fail', 'needs-check', 'out-of-data', 'query-failed'):
            with self.subTest(case=case):
                r = self.run_case(case)
                self.assertNotEqual(r['rc'], 0)
                self.assertEqual(r['report_upper_bound_bytes'], 0)

    def test_geometry_and_counter_mismatch_is_rejected(self):
        for case in ('used-over-total', 'wrong-chunk-unit', 'wrong-metadata-unit', 'fs-over-total'):
            with self.subTest(case=case):
                self.assertNotEqual(self.run_case(case)['rc'], 0)

    def test_metadata_low_water_closes_budget_before_data_exhaustion(self):
        r = self.run_case('metadata-low')
        self.assertEqual(r['rc'], 0)
        self.assertEqual(r['report_upper_bound_bytes'], 0)
        self.assertEqual(r['state'], 2)

    def test_data_low_water_clamps_without_unsigned_wrap(self):
        for case in ('data-low', 'data-empty'):
            r = self.run_case(case)
            self.assertEqual(r['rc'], 0)
            self.assertEqual(r['report_upper_bound_bytes'], 0)
            self.assertEqual(r['state'], 1)

    def test_expired_future_and_cross_boot_samples_fail_closed(self):
        for case in ('expired', 'future', 'cross-boot', 'bad-boot', 'zero-ttl'):
            with self.subTest(case=case):
                r = self.run_case(case)
                self.assertNotEqual(r['rc'], 0)
                self.assertEqual(r['report_upper_bound_bytes'], 0)

    def test_transaction_regression_is_not_accepted_as_free_space(self):
        self.assertNotEqual(self.run_case('transaction-regressed')['rc'], 0)

    def test_cp3_internal_reserve_is_not_counted_twice(self):
        r = self.run_case('normal')
        self.assertEqual(r['metadata_internal_reserve_bytes'], 1638 * 4096)
        self.assertEqual(r['metadata_physical_free_lower_bound_bytes'], (16384 - 2000 + 1638) * 4096)
        self.assertEqual(r['metadata_physical_free_upper_bound_bytes'], r['metadata_physical_free_lower_bound_bytes'])
        r = self.run_case('metadata-empty')
        self.assertEqual(r['rc'], 0)
        self.assertEqual(r['metadata_physical_free_lower_bound_bytes'], 0)
        self.assertEqual(r['metadata_physical_free_upper_bound_bytes'], 1638 * 4096)
        for case in ('metadata-impossible', 'wrong-kernel'):
            self.assertNotEqual(self.run_case(case)['rc'], 0)

    def test_allocation_and_trim_update_same_budget(self):
        a, b, c = (self.run_case(x) for x in ('normal', 'allocated', 'trimmed'))
        self.assertEqual(a['report_upper_bound_bytes'] - b['report_upper_bound_bytes'], 1048576)
        self.assertEqual(c['report_upper_bound_bytes'] - a['report_upper_bound_bytes'], 1048576)


if __name__ == '__main__':
    unittest.main()
