# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Trusted cold peer accounting with real root/tmpfs file boundaries."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[2]
NATIVE=ROOT/'MultiOS/storage/native'

@unittest.skipUnless(os.name=='posix' and shutil.which('cc') and os.geteuid()==0,
                     'Linux root/compiler required')
class SharedBootReceiptTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work=tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.work.cleanup)
        cls.probe=Path(cls.work.name)/'receipt'

    def case(self,mode,ordinary=False):
        self.assertTrue((NATIVE/'shared_boot.c').exists(),'cold accounting receipt missing')
        if not self.probe.exists():
            p=subprocess.run(['cc','-std=c11','-O2','-Wall','-Wextra','-Werror',
                '-I',str(NATIVE),str(ROOT/'Tests/host/shared_boot_probe.c'),
                str(NATIVE/'shared_boot.c'),'-o',str(self.probe)],capture_output=True,text=True)
            self.assertEqual(p.returncode,0,p.stdout+p.stderr)
        with tempfile.TemporaryDirectory(dir=None if ordinary else '/dev/shm') as folder:
            if mode=='public-parent': os.chmod(folder,0o755)
            if mode=='writable-parent': os.chmod(folder,0o777)
            p=subprocess.run([str(self.probe),mode,folder],capture_output=True,text=True)
            self.assertEqual(p.returncode,0,p.stdout+p.stderr)
            return json.loads(p.stdout)

    def test_peer_accounting_for_both_selected_slots(self):
        for mode,selected,peer in [('normal',1,2),('slot-b',2,1),('current-boot',1,2)]:
            with self.subTest(mode=mode):
                r=self.case(mode)
                self.assertEqual((r['built'],r['published'],r['read']),(0,0,0))
                self.assertEqual((r['selected'],r['peer'],r['peer_bytes']),(selected,peer,18*1048576))
                self.assertNotEqual(r['second'],0,'never overwrite an existing receipt')

    def test_only_complete_current_two_id_cold_activation_is_admitted(self):
        for mode in ('single-id','unknown-id','duplicate-id','unverified','partial-activation',
                     'shared-device','wrong-slot','uuid-nonce','snapshot','history',
                     'count-underflow','count-overflow','record-underflow','bad-boot','unequal-lv'):
            with self.subTest(mode=mode):
                self.assertNotEqual(self.case(mode)['built'],0)

    def test_identity_or_file_damage_returns_no_peer_accounting(self):
        for mode in ('cross-boot','wrong-profile','writable','hardlink','symlink','trailing','truncated'):
            with self.subTest(mode=mode):
                r=self.case(mode)
                self.assertEqual(r['published'],0)
                self.assertNotEqual(r['read'],0)
                self.assertEqual(r['invalid_zeroed'],1)

    def test_receipt_cannot_be_published_in_untrusted_parent(self):
        for mode in ('public-parent','writable-parent'):
            self.assertNotEqual(self.case(mode)['published'],0)
        self.assertNotEqual(self.case('ordinary',ordinary=True)['published'],0)

    def test_real_vendor_caller_publishes_while_held_before_readiness(self):
        binary=Path(self.work.name)/'vendor-finalize'
        p=subprocess.run(['cc','-std=c11','-O2','-Wall','-Wextra','-Werror',
            '-Wno-misleading-indentation','-DMULTIOS_PRODUCTION_VENDOR=1',
            '-I',str(NATIVE),str(ROOT/'Tests/host/production_finalize_probe.c'),
            '-o',str(binary)],capture_output=True,text=True)
        self.assertEqual(p.returncode,0,p.stderr)
        for mode,rc,published,finalized in [('receipt-success',0,1,1),('receipt-fail',1,1,0),
                ('receipt-activate-fail',1,0,0),('success',0,0,1)]:
            with self.subTest(mode=mode):
                p=subprocess.run([str(binary),mode],capture_output=True,text=True)
                self.assertEqual(p.returncode,rc,p.stdout+p.stderr)
                self.assertIn(f'receipt_published={published}',p.stdout)
                self.assertIn(f'finalized={finalized} live=0 cleaned=1',p.stdout)

if __name__=='__main__':unittest.main()
