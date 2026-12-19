# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Existing Thin A orchestration against real journal/parser and a DM ABI fake.

No block device, phone, kernel module, or privileged ioctl is used here.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
STORAGE = ROOT / 'MultiOS/storage/native'
RECOVERY = ROOT / 'MultiOS/recovery/native'


@unittest.skipUnless(os.name == 'posix' and shutil.which('cc'), 'requires Linux/WSL cc')
class ExistingActivationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.binary = Path(cls.temp.name) / 'probe'
        proc = subprocess.run([
            'cc', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
            '-DMULTIOS_TXN_HOST_FIXTURE', '-I', str(STORAGE), '-I', str(RECOVERY),
            str(ROOT/'Tests/host/existing_activation_probe.c'),
            str(STORAGE/'existing_activation.c'), str(STORAGE/'activation_txn.c'),
            str(STORAGE/'txn_hash.c'), str(STORAGE/'dm_partial.c'),
            str(RECOVERY/'thin_profile.c'), '-Wl,--wrap=ioctl',
            '-Wl,--wrap=multios_txn_advance', '-o', str(cls.binary),
        ], capture_output=True, text=True)
        if proc.returncode:
            cls.temp.cleanup()
            raise AssertionError('activation core must compile:\n'+proc.stdout+proc.stderr)

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def run_case(self, case):
        with tempfile.TemporaryDirectory() as folder:
            proc = subprocess.run([str(self.binary), case, folder], capture_output=True, text=True)
            self.assertEqual(proc.returncode, 0, proc.stdout+proc.stderr)


def make_test(case):
    def test(self):
        self.run_case(case)
    return test


for name in (
    'success', 'dynamic-dev', 'missing-id', 'pool-load', 'pool-resume',
    'a-resume', 'foreign-pool', 'foreign-a', 'status-io', 'bad-header',
    'bad-table', 'bad-uuid', 'bad-device', 'pool-readonly', 'pool-full',
    'pool-full-equal', 'pool-full-dual', 'pool-metadata-full', 'pool-out-of-space',
    'pool-needs-check', 'pool-error-policy', 'wrong-wwid', 'wrong-lun', 'wrong-guid',
    'wrong-provider', 'wrong-geometry', 'same-role', 'reopened',
    'journal-create-pool', 'journal-create-a', 'journal-resume',
    'unterminated-report', 'unterminated-expect', 'alias-profile',
    'alias-report', 'alias-expect', 'alias-why', 'bad-offset',
    'role-overlap', 'zero-guid', 'zero-chunk', 'nonterminated-paths',
    'external-success', 'external-extra-device', 'external-partial-role',
):
    setattr(ExistingActivationTests, 'test_'+name.replace('-', '_'), make_test(name))


if __name__ == '__main__':
    unittest.main()
