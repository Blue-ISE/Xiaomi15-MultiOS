# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Real upstream generation of first-install metadata, ordinary files only."""
import copy
import hashlib
import json
import os
from pathlib import Path
import tempfile
import unittest

from test_thin_metadata_contract import expected
try:
    from MultiOS.deployment import thin_a_seed as seed
except ImportError:
    seed = None


@unittest.skipUnless(os.name == 'posix' and Path('/usr/sbin/pdata_tools').is_file()
                     and Path(os.environ.get('MULTIOS_GEOMETRY_PDATA_TOOLS', '/nonexistent')).is_file(),
                     'Linux with explicit locally extended upstream tool required')
class ThinSeedTests(unittest.TestCase):
    def setUp(self):
        self.assertIsNotNone(seed, 'first-install empty Thin A builder missing')
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.tool = Path(os.environ['MULTIOS_GEOMETRY_PDATA_TOOLS'])
        self.tools = seed.PinnedTools(self.tool, hashlib.sha256(self.tool.read_bytes()).hexdigest())

    def build(self, config=None, output=None, tools=None):
        return seed.build_seed(output or self.root/'new', config or expected(), tools or self.tools)

    def test_empty_a_has_exact_recorded_geometry_and_no_b_or_mappings(self):
        record = self.build()
        folder = self.root/'new'
        self.assertEqual(record['metadata']['bytes'], 4*1024**2)
        self.assertEqual(record['metadata']['sha256'], hashlib.sha256((folder/'metadata.raw').read_bytes()).hexdigest())
        self.assertEqual(record['contract']['mapped_blocks'], 0)
        self.assertEqual(record['contract']['thin_id'], 1)
        self.assertEqual(record['contract']['transaction'], 0)
        self.assertTrue(record['contract']['recorded_metadata_geometry_verified'])
        self.assertFalse(record['deployable'])
        self.assertFalse(record['device_write_allowed'])
        self.assertTrue(record['pool_default_zeroing_required'])
        self.assertEqual(json.loads((folder/'manifest.json').read_text()), record)
        self.assertEqual((folder/'source.xml').read_bytes().count(b'<device '), 1)
        self.assertNotIn(b'mapping ', (folder/'source.xml').read_bytes())

    def test_existing_directory_is_preserved_without_overwrite(self):
        folder = self.root/'new'; folder.mkdir()
        keep = folder/'metadata.raw'; keep.write_bytes(b'KEEP')
        with self.assertRaises(FileExistsError): self.build()
        self.assertEqual(keep.read_bytes(), b'KEEP')
        self.assertEqual(list(folder.iterdir()), [keep])

    def test_unpinned_tools_refused_before_output_creation(self):
        with self.assertRaises(ValueError):
            self.build(tools=seed.PinnedTools(self.tool, 'f'*64))
        self.assertFalse((self.root/'new').exists())

    def test_failed_geometry_keeps_evidence_without_completion_manifest(self):
        plain = Path('/usr/sbin/pdata_tools')
        tools = seed.PinnedTools(plain, hashlib.sha256(plain.read_bytes()).hexdigest())
        with self.assertRaises(ValueError): self.build(tools=tools)
        folder = self.root/'new'
        self.assertTrue((folder/'metadata.raw').is_file())
        self.assertTrue((folder/'4-thin_dump.stderr').is_file())
        self.assertFalse((folder/'manifest.json').exists())

    def test_seed_requires_id_one_aligned_a_not_larger_than_pool(self):
        for mutate in (lambda c: c.update(thin_id=2),
                       lambda c: c.update(virtual_sectors=128*1025),
                       lambda c: c.update(virtual_sectors=127),
                       lambda c: c['binding']['roles']['metadata'].update(sectors512=8193)):
            config = copy.deepcopy(expected()); mutate(config)
            with self.subTest(config=config), self.assertRaises(ValueError): self.build(config)
            self.assertFalse((self.root/'new').exists())

    def test_linked_output_parent_or_tool_refused(self):
        (self.root/'link').symlink_to(self.root, target_is_directory=True)
        with self.assertRaises(ValueError): self.build(output=self.root/'link'/'new')
        linked = self.root/'pdata_tools'; linked.symlink_to(self.tool)
        with self.assertRaises(ValueError):
            self.build(tools=seed.PinnedTools(linked, self.tools.sha256))
        self.assertFalse((self.root/'new').exists())


if __name__ == '__main__': unittest.main()
