# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Cold ordinary-file publication tests; no block devices or phone access."""
import copy
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest import mock

from MultiOS.deployment import thin_metadata_backup as backup


def binding():
    return {
        'schema': 1, 'pool_uuid': '11111111-2222-4333-8444-555555555555',
        'profile_sha256': 'a' * 64,
        'disk': {'wwid': r't10.SKhynix\0disk\0', 'lun': 0, 'bytes': 1024**3,
                 'logical_bytes': 4096, 'guid': '22222222-2222-4333-8444-555555555555'},
        'roles': {
            'metadata': {'guid': '33333333-2222-4333-8444-555555555555', 'start512': 2048, 'sectors512': 8192},
            'data': {'guid': '44444444-2222-4333-8444-555555555555', 'start512': 10240, 'sectors512': 131072},
            'backup': {'guid': '55555555-2222-4333-8444-555555555555', 'start512': 141312, 'sectors512': 32768},
        },
        'data_state': {'scope': 'external-cold-data-generation',
                       'epoch': '66666666-2222-4333-8444-555555555555',
                       'generation': 7, 'proof_sha256': 'b' * 64},
    }


class BindingTests(unittest.TestCase):
    def test_exact_generation_binding_and_invalid_identities(self):
        self.assertEqual(backup.validate_binding(binding()), binding())
        for mutate in (
            lambda b: b['data_state'].update(generation=True),
            lambda b: b['data_state'].update(proof_sha256='0' * 64),
            lambda b: b['disk'].update(wwid='bad\0id'),
            lambda b: b['roles']['backup'].update(start512=2048),
            lambda b: b['roles']['data'].update(guid=b['roles']['metadata']['guid']),
            lambda b: b['roles']['data'].update(sectors512=2**64),
            lambda b: b.update(extra='unknown'),
        ):
            value = binding(); mutate(value)
            with self.subTest(value=value), self.assertRaises(ValueError):
                backup.validate_binding(value)


@unittest.skipUnless(os.name == 'posix' and Path('/usr/sbin/pdata_tools').is_file(),
                     'Linux with existing thin-provisioning-tools required')
class PublicationTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.store = self.root / 'backup'; self.store.mkdir()
        self.metadata = self.root / 'metadata.raw'
        self.metadata.write_bytes(bytes(4 * 1024**2))
        self.xml = self.root / 'metadata.xml'
        self.xml.write_text('<superblock uuid="" time="0" transaction="8" data_block_size="128" nr_data_blocks="1024">'
                            '<device dev_id="1" mapped_blocks="1" transaction="8" creation_time="0" snap_time="0">'
                            '<single_mapping origin_block="0" data_block="0" time="0" />'
                            '</device></superblock>')
        result = subprocess.run(['/usr/sbin/thin_restore', '-i', str(self.xml), '-o', str(self.metadata)],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        executable = Path('/usr/sbin/pdata_tools')
        self.tool = backup.PinnedTools(executable, hashlib.sha256(executable.read_bytes()).hexdigest())

    def tearDown(self):
        self.temp.cleanup()

    def publish(self, state=None):
        return backup.publish(self.metadata, self.store, state or binding(), self.tool)

    def test_real_tools_publish_versions_and_independent_restore_copy(self):
        version = self.publish()
        result = backup.stage_restore(self.store, version, binding(), self.root / 'restored.raw', self.tool)
        self.assertEqual((self.root / 'restored.raw').read_bytes(), self.metadata.read_bytes())
        self.assertFalse(result['device_write_allowed'])
        self.assertEqual(result['metadata']['bytes'], 4 * 1024**2)
        other = binding(); other['data_state']['generation'] += 1
        second = self.publish(other)
        self.assertNotEqual(version, second)
        self.assertTrue((self.store / version / 'manifest.json').is_file())
        with self.assertRaises(ValueError):
            backup.stage_restore(self.store, version, other, self.root / 'stale.raw', self.tool)
        self.assertFalse((self.root / 'stale.raw').exists())

    def test_corrupt_metadata_manifest_or_tool_digest_refused(self):
        for kind in ('metadata', 'manifest', 'tool'):
            with self.subTest(kind=kind):
                version = self.publish()
                folder = self.store / version
                tool = self.tool
                if kind == 'metadata':
                    with (folder / 'metadata.raw').open('r+b') as stream:
                        stream.seek(4096); stream.write(b'changed')
                elif kind == 'manifest':
                    manifest = json.loads((folder / 'manifest.json').read_text())
                    manifest['binding']['profile_sha256'] = 'c' * 64
                    (folder / 'manifest.json').write_text(json.dumps(manifest))
                else:
                    tool = backup.PinnedTools(self.tool.path, 'f' * 64)
                with self.assertRaises(ValueError):
                    backup.stage_restore(self.store, version, binding(), self.root / ('restore-' + kind + '.raw'), tool)
                self.assertFalse((self.root / ('restore-' + kind + '.raw')).exists())

    def test_mismatched_role_or_data_epoch_refused_before_output(self):
        version = self.publish()
        for field in ('pool_uuid', 'profile', 'epoch', 'generation', 'role'):
            state = copy.deepcopy(binding())
            if field == 'pool_uuid': state[field] = '77777777-2222-4333-8444-555555555555'
            elif field == 'profile': state['profile_sha256'] = 'c' * 64
            elif field == 'epoch': state['data_state'][field] = '77777777-2222-4333-8444-555555555555'
            elif field == 'generation': state['data_state'][field] += 1
            else: state['roles']['data']['start512'] += 8
            with self.subTest(field=field), self.assertRaises(ValueError):
                backup.stage_restore(self.store, version, state, self.root / 'wrong.raw', self.tool)
            self.assertFalse((self.root / 'wrong.raw').exists())

    def test_publication_fsync_failure_never_exposes_committed_version(self):
        with mock.patch.object(backup, '_sync_dir', side_effect=OSError('injected fsync failure')):
            with self.assertRaises(OSError): self.publish()
        self.assertFalse(any(p.name.startswith('v-') for p in self.store.iterdir()))
        self.assertTrue(any(p.name.startswith('.pending-') for p in self.store.iterdir()))

    def test_late_publication_fsync_reports_visible_uncertain_version(self):
        original = backup._sync_dir
        calls = 0
        def fail_parent(fd):
            nonlocal calls
            calls += 1
            if calls == 2: raise OSError('late publication directory fsync')
            original(fd)
        with mock.patch.object(backup, '_sync_dir', side_effect=fail_parent):
            with self.assertRaises(backup.PublicationUncertain) as raised: self.publish()
        failure = raised.exception
        self.assertTrue(failure.preserve)
        self.assertTrue(failure.reconcile_required)
        self.assertIsNone(failure.destination)
        self.assertTrue((self.store / failure.version / 'manifest.json').is_file())
        self.assertIn('fsync', failure.reconcile)

    def test_late_restore_fsync_reports_visible_uncertain_destination(self):
        version = self.publish()
        output = self.root / 'uncertain.raw'
        with mock.patch.object(backup, '_sync_dir', side_effect=OSError('late restore directory fsync')):
            with self.assertRaises(backup.PublicationUncertain) as raised:
                backup.stage_restore(self.store, version, binding(), output, self.tool)
        failure = raised.exception
        self.assertTrue(failure.preserve)
        self.assertTrue(failure.reconcile_required)
        self.assertEqual(failure.version, version)
        self.assertEqual(failure.destination, output)
        self.assertEqual(output.read_bytes(), self.metadata.read_bytes())

    def test_bad_upstream_metadata_and_source_aliases_refused(self):
        self.metadata.write_bytes(bytes(4 * 1024**2))
        with self.assertRaises(ValueError): self.publish()
        self.assertFalse(any(p.name.startswith('v-') for p in self.store.iterdir()))
        alias = self.root / 'alias.raw'; alias.symlink_to(self.metadata)
        with self.assertRaises(ValueError):
            backup.publish(alias, self.store, binding(), self.tool)

    def test_partial_copy_failure_preserves_pending_and_prior_version(self):
        version = self.publish()
        original = (self.store / version / 'metadata.raw').read_bytes()
        with mock.patch.object(backup, 'write_all', side_effect=OSError('injected copy failure')):
            with self.assertRaises(OSError): self.publish()
        self.assertEqual((self.store / version / 'metadata.raw').read_bytes(), original)
        self.assertEqual(len([p for p in self.store.iterdir() if p.name.startswith('v-')]), 1)

    def test_existing_restore_output_and_traversal_refused(self):
        version = self.publish()
        output = self.root / 'kept.raw'; output.write_bytes(b'keep')
        with self.assertRaises(FileExistsError):
            backup.stage_restore(self.store, version, binding(), output, self.tool)
        self.assertEqual(output.read_bytes(), b'keep')
        with self.assertRaises(ValueError):
            backup.stage_restore(self.store, '../' + version, binding(), self.root / 'escape.raw', self.tool)

    def test_restore_copy_failure_keeps_partial_out_of_named_output(self):
        version = self.publish()
        output = self.root / 'restored.raw'
        with mock.patch.object(backup, 'write_all', side_effect=OSError('injected restore copy failure')):
            with self.assertRaises(OSError):
                backup.stage_restore(self.store, version, binding(), output, self.tool)
        self.assertFalse(output.exists())
        self.assertTrue(any(p.name.startswith('.restore-') for p in self.root.iterdir()))


if __name__ == '__main__': unittest.main()
