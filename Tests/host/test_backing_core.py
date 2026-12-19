# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Check that the portable tests use the exact code shipped in the patches."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
PATCHES = HERE.parents[1] / 'BuildSystem' / 'build_os4' / 'patches'
GCC = shutil.which('gcc')
CASES = (
    ('envelope', 'P16-0007-f2fs-backing-envelope.patch', 'backing-envelope-core.h'),
    ('growth', 'P16-0008-f2fs-single-section-growth.patch', 'f2fs_backing_growth_core.h'),
)


class BackingTests(unittest.TestCase):
    def test_headers_match_patch(self):
        for name, patch, filename in CASES:
            with self.subTest(name=name):
                diff = (PATCHES / patch).read_bytes()
                marker = b'+++ b/fs/f2fs/' + filename.encode() + b'\n'
                self.assertEqual(diff.count(marker), 1)
                hunk, additions = diff.split(marker)[1].split(b'\n', 1)
                self.assertTrue(hunk.startswith(b'@@ -0,0 +1,'))
                count = int(hunk.split(b'+1,')[1].split()[0])
                rows = additions.splitlines(keepends=True)[:count]
                self.assertEqual(len(rows), count)
                self.assertTrue(all(row.startswith(b'+') for row in rows))
                header = HERE / f'f2fs_backing_{name}_core.h'
                self.assertEqual(header.read_bytes(), b''.join(row[1:] for row in rows))

    @unittest.skipUnless(GCC, 'GCC required')
    def test_native_cores(self):
        for name, _, _ in CASES:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                source = HERE / f'f2fs_backing_{name}_core_test.c'
                program = Path(tmp) / 'probe.exe'
                subprocess.run([GCC, '-std=c11', '-Wall', '-Wextra', '-Werror',
                                '-O2', str(source), '-o', str(program)], check=True)
                subprocess.run([str(program)], check=True, timeout=30)
