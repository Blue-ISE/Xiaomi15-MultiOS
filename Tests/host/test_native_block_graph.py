# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[2]

@unittest.skipUnless(os.name=='posix' and shutil.which('cc'),'ordinary Linux native C build required')
class NativeBlockGraphTests(unittest.TestCase):
    def test_disjoint_android_maps_and_unsafe_aliases(self):
        native=ROOT/'MultiOS/storage/native'
        with tempfile.TemporaryDirectory() as directory:
            binary=Path(directory)/'probe'
            build=subprocess.run(['cc','-std=c11','-O2','-Wall','-Wextra','-Werror','-I',str(native),
                str(ROOT/'Tests/host/native_block_graph_probe.c'),str(native/'block_graph.c'),'-o',str(binary)],capture_output=True,text=True)
            self.assertEqual(build.returncode,0,build.stderr)
            modes=('good','meta-used','data-used','transitive','whole-disk','mounted','mounted-alias','wrong-uuid',
                   'wrong-unit','overlap','unknown-dep','cycle','duplicate-dev','duplicate-name','reserved','inactive',
                   'suspended','overflow','logical-mismatch','same-role','missing','unterminated','zero-uuid','self-parent',
                   'duplicate-uuid','bad-role-string','opaque-backing','empty-good','empty-active','empty-mounted',
                   'empty-suspended','empty-backed','empty-reserved','empty-referenced','empty-raw',
                   'loop-good','loop-protected','loop-transitive','loop-writable','loop-unknown','loop-no-inode','loop-cycle')
            for mode in modes:
                run=subprocess.run([str(binary),mode],capture_output=True,text=True,timeout=2)
                with self.subTest(mode=mode):
                    self.assertEqual(run.returncode,0,run.stderr)
                    self.assertIn('accepted='+str(int(mode in ('good','empty-good','loop-good')))+' ',run.stdout)
                    if mode=='good':self.assertIn('unrelated=2 ',run.stdout)

if __name__=='__main__':unittest.main()
