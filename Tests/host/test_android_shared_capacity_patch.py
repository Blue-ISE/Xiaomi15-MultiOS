# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Method-scoped framework cap transformation and upstream DEX assembly checks."""
import importlib.util
from pathlib import Path
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / 'MultiOS/storage/android/patch_shared_capacity.py'


class AndroidSharedCapacityPatchTests(unittest.TestCase):
    def setUp(self):
        self.assertTrue(SCRIPT.is_file(), 'method-scoped shared-capacity patcher missing')
        spec = importlib.util.spec_from_file_location('shared_capacity_patch', SCRIPT)
        self.module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.module)

    @staticmethod
    def fixture(owner, name, proto):
        return f'''.class public {owner}
.super Ljava/lang/Object;
.method public {name}{proto}
    .registers 12
    .param p1, "volumeUuid"
    const-wide/16 v0, 0x123
    return-wide v0
.end method
.method public untouched()J
    .registers 2
    const-wide/16 v0, 0x456
    return-wide v0
.end method
'''

    def test_wraps_only_exact_public_instance_method_without_register_rewrite(self):
        for owner, name, proto, end in self.module.TARGETS:
            before = self.fixture(owner, name, proto)
            after, report = self.module.patch_class(before, owner, name, proto, end)
            self.assertIn('.registers 12', after)
            self.assertIn('.param p1, "volumeUuid"', after)
            self.assertIn('const-wide/16 v0, 0x123', after)
            self.assertEqual(after.count(f'.method public {name}{proto}'), 1)
            self.assertIn(f'invoke-virtual/range {{p0 .. p{end}}}, {owner}->multiosOriginal_{name}{proto}', after)
            self.assertIn('if-nez p0, :multios_unchanged', after)
            self.assertIn('Ljava/io/File;->getUsableSpace()J', after)
            self.assertIn('Ljava/lang/Math;->min(JJ)J', after)
            self.assertIn(before[before.index('.method public untouched'):], after)
            self.assertEqual(report['original_return_count'], 1)
            self.assertNotIn('SystemProperties', after)

    def test_rejects_missing_duplicate_static_and_already_patched_methods(self):
        owner, name, proto, end = self.module.TARGETS[0]
        original = self.fixture(owner, name, proto)
        cases = [original.replace(name, 'other'),
                 original.replace(name, 'unrelatedSuffix'+name),
                 original + original[original.index('.method public '+name):original.index('.method public untouched')],
                 original.replace('.method public '+name, '.method public static '+name)]
        patched, _ = self.module.patch_class(original, owner, name, proto, end)
        cases.append(patched)
        for text in cases:
            with self.subTest(text=text[:80]), self.assertRaises(ValueError):
                self.module.patch_class(text, owner, name, proto, end)

    def test_multiple_returns_keep_original_finally_and_catch_structure(self):
        owner, name, proto, end = self.module.TARGETS[0]
        original = self.fixture(owner, name, proto).replace(
            '    return-wide v0\n.end method',
            '    :try_start\n    return-wide v0\n    :try_end\n'
            '    .catchall {:try_start .. :try_end} :handler\n'
            '    :handler\n    return-wide v0\n.end method', 1)
        patched, report = self.module.patch_class(original, owner, name, proto, end)
        self.assertIn('.catchall {:try_start .. :try_end} :handler', patched)
        self.assertEqual(report['original_return_count'], 2)

    def test_wrong_tool_and_source_pins_rejected_before_output(self):
        with tempfile.TemporaryDirectory() as directory:
            p = Path(directory)
            source = p/'services.jar'
            source.write_bytes(b'not a jar')
            tool = p/'tools.jar'
            tool.write_bytes(b'not a tool')
            with self.assertRaises(ValueError):
                self.module.build(source, '0'*64, tool, '0'*64, p/'output')
            self.assertFalse((p/'output').exists())

    def test_jar_repack_keeps_source_zipinfo_offsets_and_unaffected_entries(self):
        with tempfile.TemporaryDirectory() as directory:
            p = Path(directory)
            with zipfile.ZipFile(p/'source.jar', 'w') as jar:
                jar.comment = b'keep archive comment'
                jar.writestr('classes.dex', b'old dex')
                jar.writestr('META-INF/MANIFEST.MF', b'Manifest-Version: 1.0\n')
                jar.writestr('unrelated.xml', b'preserve me')
            with zipfile.ZipFile(p/'source.jar') as original:
                offsets = [entry.header_offset for entry in original.infolist()]
                self.assertTrue(hasattr(self.module, 'pack_jar'), 'safe original-metadata JAR packer missing')
                self.module.pack_jar(original, p/'candidate.jar', {'classes.dex': b'longer new dex'})
                self.assertEqual(offsets, [entry.header_offset for entry in original.infolist()])
                self.assertEqual(original.read('unrelated.xml'), b'preserve me')
                with zipfile.ZipFile(p/'candidate.jar') as candidate:
                    self.assertEqual(candidate.comment, original.comment)
                    self.assertEqual(candidate.namelist(), original.namelist())
                    self.assertEqual(candidate.read('unrelated.xml'), original.read('unrelated.xml'))

    def test_target_verifier_rejects_field_and_unrelated_method_changes(self):
        owner, name, proto, end = self.module.TARGETS[0]
        original = self.fixture(owner, name, proto).replace('.super Ljava/lang/Object;',
            '.super Ljava/lang/Object;\n.field static final KEEP:I = 0x123')
        patched, _ = self.module.patch_class(original, owner, name, proto, end)
        self.module.verify_target(original, patched, owner, name, proto)
        for changed in (patched.replace('KEEP:I = 0x123', 'KEEP:I = 0x124'),
                        patched.replace('const-wide/16 v0, 0x456', 'const-wide/16 v0, 0x457')):
            with self.subTest(changed=changed[:70]), self.assertRaises(ValueError):
                self.module.verify_target(original, changed, owner, name, proto)


if __name__ == '__main__':
    unittest.main()
