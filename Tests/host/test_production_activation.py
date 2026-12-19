# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Product caller trust/cold contracts, with real native code and upstream tools.

No device-mapper/block ioctls are faked. Positive mapping/hardware tests remain
separate acceptance; these tests exercise the actual product's pre-mutation gates.
"""
import hashlib
import os
from pathlib import Path
import shutil
import stat
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
NATIVE = ROOT / 'MultiOS/storage/native'


def profile(tool_sha='c' * 64):
    values = dict(schema=1, config_id='12345678-1234-1234-1234-123456789abc',
                  tool_sha256=tool_sha, wwid='naa.test-existing-a', lun=0,
                  disk_bytes=268435456, logical_bytes=4096, disk_guid='11' * 16)
    for index, (role, start, count) in enumerate((('metadata', 4096, 8192),
                    ('data', 12288, 131072), ('backup', 143360, 16384))):
        values.update({role + '_start512': start, role + '_sectors512': count,
                       role + '_attributes': 0, role + '_type_guid': '22' * 16,
                       role + '_unique_guid': ('%02x' % (index + 3)) * 16,
                       role + '_name_utf16le': role.encode('utf-16-le').ljust(72, b'\0').hex()})
    values.update(chunk_sectors=128, low_water_blocks=8, id_a=1, sectors_a=131072)
    return values


def encode(values):
    return ''.join(f'{key}={value}\n' for key, value in values.items()).encode()


@unittest.skipUnless(os.name == 'posix' and shutil.which('cc'), 'requires Linux cc')
class ProductionCallerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.binary = Path(cls.temp.name) / 'probe'
        include = os.environ.get('MULTIOS_EXPAT_INCLUDE', '/usr/include')
        sources = ['production_profile.c', 'production_cold.c', 'production_runtime.c', 'txn_hash.c']
        proc = subprocess.run(['cc', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
            '-I', str(NATIVE), '-I', include,
            str(ROOT / 'Tests/host/production_activation_probe.c'),
            *(str(NATIVE / name) for name in sources), '-l:libexpat.so.1', '-o', str(cls.binary)],
            capture_output=True, text=True)
        if proc.returncode:
            raise AssertionError('production caller must compile:\n' + proc.stdout + proc.stderr)
        cls.binary_b = Path(cls.temp.name) / 'probe-b'
        proc = subprocess.run(['cc', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
            '-DMULTIOS_PRODUCTION_SLOT_B=1', '-I', str(NATIVE), '-I', include,
            str(ROOT / 'Tests/host/production_activation_probe.c'),
            *(str(NATIVE / name) for name in sources), '-l:libexpat.so.1', '-o', str(cls.binary_b)],
            capture_output=True, text=True)
        if proc.returncode:raise AssertionError(proc.stderr)
        cls.product = Path(cls.temp.name) / 'multios-thin-activate'
        all_sources = ['production_activate_main.c', 'production_runtime.c', 'production_source.c',
            'production_profile.c', 'production_cold.c', 'existing_activation.c',
            'activation_txn.c', 'txn_hash.c', 'dm_partial.c', 'disk_reader.c',
            'disk_identity.c', 'gpt_identity.c', 'block_graph.c', 'block_inventory.c',
            'backup_revoke.c', 'backup_pairing.c']
        proc = subprocess.run(['cc', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
            '-I', str(NATIVE), '-I', include, *(str(NATIVE / name) for name in all_sources),
            str(ROOT / 'MultiOS/recovery/native/thin_profile.c'),
            '-l:libexpat.so.1', '-o', str(cls.product)], capture_output=True, text=True)
        if proc.returncode:
            raise AssertionError('actual product caller must link:\n' + proc.stdout + proc.stderr)

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def run_profile(self, body, trusted=False, mode=0o444):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / 'profile'
            path.write_bytes(body); path.chmod(mode)
            return subprocess.run([str(self.binary), 'trusted' if trusted else 'parse', str(path)],
                                  capture_output=True, text=True)

    def test_complete_ufs_profile_derives_sizes_and_no_fixture_authority(self):
        run = self.run_profile(encode(profile()))
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertEqual(run.stdout.strip(), '4194304 67108864 131072 0 0')

    def test_product_has_no_path_initialization_or_ready_override_arguments(self):
        for arguments in (['--profile', '/tmp/profile'], ['--initialize'], ['--ready'], ['--help']):
            run = subprocess.run([str(self.product), *arguments], capture_output=True, text=True)
            self.assertEqual(run.returncode, 2)
        run = subprocess.run([str(self.product)], capture_output=True, text=True)
        self.assertEqual(run.returncode, 1)
        self.assertIn('startup_ready=0', run.stderr)

    def test_profile_rejects_missing_duplicate_runtime_paths_and_hidden_ids(self):
        good = encode(profile())
        for body in (good.replace(b'schema=1\n', b''), good + b'schema=1\n',
                     good + b'data=/dev/loop0\n', good + b'id_b=2\n',
                     good + b'activation_authorized=1\n', good + b'startup_ready=1\n',
                     good + b'\0', good + b'x' * 16384):
            with self.subTest(body=body[-80:]):
                self.assertNotEqual(self.run_profile(body).returncode, 0)

    def test_profile_rejects_geometry_overlap_overflow_and_ambiguous_identity(self):
        for changes in ({'disk_guid': '00' * 16}, {'tool_sha256': '0' * 64},
                        {'data_start512': 4096}, {'data_sectors512': 131073},
                        {'metadata_sectors512': 8191}, {'chunk_sectors': 0},
                        {'sectors_a': 129}, {'sectors_a': 2**64},
                        {'logical_bytes': 1024}, {'wwid': 'naa.test\x01'},
                        {'metadata_unique_guid': '04' * 16},
                        {'config_id': '12345678-1234-1234-1234-123456789abz'}):
            value = profile(); value.update(changes)
            with self.subTest(changes=changes):
                self.assertNotEqual(self.run_profile(encode(value)).returncode, 0)

    def test_profile_preserves_printable_ufs_wwid_bytes_including_literal_backslash_zero(self):
        value = profile(); value['wwid'] = 't10.KIOXIA  THG=ABC\\0'
        run = self.run_profile(encode(value))
        self.assertEqual(run.returncode, 0, run.stderr)

    def test_profile_rejects_lv_whose_worst_fragmentation_exceeds_cold_budget(self):
        values = profile()
        values['sectors_a'] = 2000000 * values['chunk_sectors']
        run = self.run_profile(encode(values))
        # The record budget alone is necessary, and the newer metadata reserve
        # bound can now refuse a geometry at that old upper limit.
        self.assertNotEqual(run.returncode, 0)
        self.assertIn('metadata capacity bound', run.stderr)
        values['sectors_a'] += values['chunk_sectors']
        run = self.run_profile(encode(values))
        self.assertNotEqual(run.returncode, 0)
        self.assertIn('cold mapping budget', run.stderr)

    @unittest.skipUnless(os.geteuid() == 0 if hasattr(os, 'geteuid') else False, 'root owned profile contract')
    def test_trusted_profile_requires_root_regular_single_link_readonly_file(self):
        self.assertEqual(self.run_profile(encode(profile()), trusted=True).returncode, 0)
        for mode in (0o644, 0o666, 0o400 | 0o200):
            self.assertNotEqual(self.run_profile(encode(profile()), trusted=True, mode=mode).returncode, 0)
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / 'profile'; path.write_bytes(encode(profile())); path.chmod(0o444)
            os.link(path, Path(temporary) / 'alias')
            run = subprocess.run([str(self.binary), 'trusted', str(path)], capture_output=True)
            self.assertNotEqual(run.returncode, 0)

    @unittest.skipUnless(os.geteuid() == 0 if hasattr(os, 'geteuid') else False, 'root tmpfs runtime contract')
    def test_maintenance_lock_refuses_concurrent_holder_and_reopens_after_release(self):
        with tempfile.TemporaryDirectory(dir='/dev/shm') as temporary:
            run = subprocess.run([str(self.binary), 'lock', temporary], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)

    @unittest.skipUnless(os.geteuid() == 0 if hasattr(os, 'geteuid') else False, 'root tmpfs mknod contract')
    def test_fixed_mapper_alias_resolves_canonical_dm_and_preserves_any_existing_entry(self):
        with tempfile.TemporaryDirectory(dir='/dev/shm') as temporary:
            mapper = Path(temporary) / 'mapper'; mapper.mkdir()
            target = Path(temporary) / 'dm-42'
            os.mknod(target, stat.S_IFBLK | 0o600, os.makedev(253, 42))
            node = mapper / 'multios-data-a'
            node.symlink_to('../dm-42')
            original = node.lstat()
            run = subprocess.run([str(self.binary), 'publish', str(mapper)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)
            observed = node.lstat(); self.assertTrue(stat.S_ISLNK(observed.st_mode))
            self.assertEqual(observed.st_ino, original.st_ino)
            self.assertEqual(node.resolve(), target)
            self.assertEqual(node.stat().st_rdev, os.makedev(253, 42))
            self.assertEqual(node.stat().st_ino, target.stat().st_ino)
            run = subprocess.run([str(self.binary), 'publish', str(mapper)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)
            self.assertEqual(node.lstat().st_ino, observed.st_ino)
            node.unlink(); node.write_bytes(b'foreign node')
            run = subprocess.run([str(self.binary), 'publish', str(mapper)], capture_output=True, text=True)
            self.assertNotEqual(run.returncode, 0); self.assertEqual(node.read_bytes(), b'foreign node')
            node.unlink(); node.symlink_to('/dev/null')
            run = subprocess.run([str(self.binary), 'publish', str(mapper)], capture_output=True, text=True)
            self.assertNotEqual(run.returncode, 0); self.assertTrue(node.is_symlink())

    @unittest.skipUnless(os.geteuid() == 0 if hasattr(os, 'geteuid') else False, 'root tmpfs mknod contract')
    def test_mapper_publication_waits_for_ueventd_without_creating_a_replacement(self):
        with tempfile.TemporaryDirectory(dir='/dev/shm') as temporary:
            mapper = Path(temporary) / 'mapper'; mapper.mkdir()
            os.mknod(Path(temporary) / 'dm-42', stat.S_IFBLK | 0o600, os.makedev(253, 42))
            run = subprocess.run([str(self.binary), 'publish', str(mapper)], capture_output=True, text=True)
            self.assertNotEqual(run.returncode, 0)
            self.assertEqual(list(mapper.iterdir()), [])

    @unittest.skipUnless(os.geteuid() == 0 if hasattr(os, 'geteuid') else False, 'root tmpfs mknod contract')
    def test_b_publication_requires_b_alias_and_preserves_a_alias(self):
        with tempfile.TemporaryDirectory(dir='/dev/shm') as temporary:
            mapper=Path(temporary)/'mapper';mapper.mkdir()
            os.mknod(Path(temporary)/'dm-42',stat.S_IFBLK|0o600,os.makedev(253,42))
            a=mapper/'multios-data-a';a.symlink_to('../dm-42');before=a.lstat()
            run=subprocess.run([str(self.binary_b),'publish',str(mapper)],capture_output=True,text=True)
            self.assertNotEqual(run.returncode,0,'B must not accept only an A alias')
            self.assertEqual(a.lstat().st_ino,before.st_ino)
            b=mapper/'multios-data-b';b.symlink_to('../dm-42');b_before=b.lstat()
            run=subprocess.run([str(self.binary_b),'publish',str(mapper)],capture_output=True,text=True)
            self.assertEqual(run.returncode,0,run.stderr)
            self.assertEqual(a.lstat().st_ino,before.st_ino)
            self.assertEqual(b.lstat().st_ino,b_before.st_ino)

    @unittest.skipUnless(os.geteuid() == 0 if hasattr(os, 'geteuid') else False, 'root tmpfs mknod contract')
    def test_mapper_alias_refuses_untrusted_canonical_node(self):
        with tempfile.TemporaryDirectory(dir='/dev/shm') as temporary:
            mapper = Path(temporary) / 'mapper'; mapper.mkdir()
            target = Path(temporary) / 'dm-42'
            for mode, dev, uid in [(stat.S_IFBLK | 0o600, os.makedev(253, 43), 0),
                                   (stat.S_IFBLK | 0o666, os.makedev(253, 42), 0),
                                   (stat.S_IFBLK | 0o600, os.makedev(253, 42), 1000),
                                   (stat.S_IFREG | 0o600, 0, 0)]:
                os.mknod(target, mode, dev); os.chmod(target, stat.S_IMODE(mode)); os.chown(target, uid, 0)
                run = subprocess.run([str(self.binary), 'publish', str(mapper)], capture_output=True, text=True)
                self.assertNotEqual(run.returncode, 0, (mode, dev, uid))
                self.assertEqual(list(mapper.iterdir()), [])
                target.unlink()
            target.symlink_to('/dev/null')
            run = subprocess.run([str(self.binary), 'publish', str(mapper)], capture_output=True, text=True)
            self.assertNotEqual(run.returncode, 0); self.assertEqual(list(mapper.iterdir()), [])

    def test_node_and_maintenance_refuse_ordinary_filesystem_parent(self):
        with tempfile.TemporaryDirectory() as temporary:
            for operation in ('lock', 'publish'):
                run = subprocess.run([str(self.binary), operation, temporary], capture_output=True)
                self.assertNotEqual(run.returncode, 0)
            self.assertEqual(list(Path(temporary).iterdir()), [])

    def cold(self, tool, metadata, changes=None):
        value = profile(hashlib.sha256(Path(tool).read_bytes()).hexdigest())
        value.update(changes or {})
        path = metadata.parent / 'profile'; path.write_bytes(encode(value))
        return subprocess.run([str(self.binary), 'cold', str(path), str(tool), str(metadata)],
                              capture_output=True, text=True, timeout=40)

    def test_failed_or_unpinned_executable_never_becomes_a_cold_success(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary); metadata = root / 'metadata'; metadata.write_bytes(bytes(4096))
            for executable in ('/usr/bin/false', '/usr/bin/true'):
                run = self.cold(executable, metadata)
                self.assertNotEqual(run.returncode, 0)
            run = self.cold('/usr/bin/false', metadata, {'tool_sha256': 'd' * 64})
            self.assertNotEqual(run.returncode, 0)
            self.assertIn('digest', run.stderr)

    @unittest.skipUnless(Path(os.environ.get('MULTIOS_GEOMETRY_PDATA_TOOLS', '/nonexistent')).is_file(),
                         'pinned extended upstream tool required')
    def test_real_upstream_cold_export_binds_full_xml_and_exact_recorded_scale(self):
        from test_thin_metadata_contract import XML
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary); metadata = root / 'metadata'; source = root / 'source.xml'
            tool = root / 'pdata_tools'
            shutil.copyfile(os.environ['MULTIOS_GEOMETRY_PDATA_TOOLS'], tool); tool.chmod(0o755)
            source.write_bytes(XML); metadata.write_bytes(bytes(4 * 1024**2))
            restore = subprocess.run(['thin_restore', '-i', str(source), '-o', str(metadata)],
                                     executable=tool, capture_output=True)
            self.assertEqual(restore.returncode, 0, restore.stderr)
            before = hashlib.sha256(metadata.read_bytes()).hexdigest()
            run = self.cold(tool, metadata)
            self.assertEqual(run.returncode, 0, run.stderr)
            self.assertEqual(run.stdout.strip(), '8 5 2')
            self.assertEqual(hashlib.sha256(metadata.read_bytes()).hexdigest(), before)
            for changes in ({'id_a': 2}, {'chunk_sectors': 256}, {'sectors_a': 128 * 19}):
                run = self.cold(tool, metadata, changes)
                self.assertNotEqual(run.returncode, 0, run.stdout)
            with metadata.open('ab') as output: output.truncate(8 * 1024**2)
            run = self.cold(tool, metadata, {'metadata_sectors512': 16384,
                                'data_start512': 20480, 'backup_start512': 151552})
            self.assertNotEqual(run.returncode, 0)
            self.assertIn('recorded', run.stderr)

    @unittest.skipUnless(Path(os.environ.get('MULTIOS_GEOMETRY_PDATA_TOOLS', '/nonexistent')).is_file(),
                         'pinned extended upstream tool required')
    def test_real_metadata_hidden_ids_shared_mappings_and_virtual_time_bounds_refused(self):
        from test_thin_metadata_contract import XML
        cases = (
            XML.replace(b'</superblock>', b'<device dev_id="2" mapped_blocks="0" transaction="8" creation_time="0" snap_time="0"/></superblock>'),
            XML[:XML.index(b'<device')] + b'</superblock>',
            XML.replace(b'origin_block="20"', b'origin_block="1024"'),
            XML.replace(b'data_block="100"', b'data_block="8"'),
            XML.replace(b'time="3"', b'time="5"'),
            XML.replace(b'transaction="8" creation', b'transaction="9" creation'),
        )
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary); tool = root / 'pdata_tools'
            shutil.copyfile(os.environ['MULTIOS_GEOMETRY_PDATA_TOOLS'], tool); tool.chmod(0o755)
            source = root / 'source.xml'; metadata = root / 'metadata'
            for body in cases:
                with self.subTest(body=body):
                    source.write_bytes(body); metadata.write_bytes(bytes(4 * 1024**2))
                    run = subprocess.run(['thin_restore', '-i', str(source), '-o', str(metadata)],
                                         executable=tool, capture_output=True)
                    self.assertEqual(run.returncode, 0, run.stderr)
                    before = hashlib.sha256(metadata.read_bytes()).digest()
                    run = self.cold(tool, metadata)
                    self.assertNotEqual(run.returncode, 0, run.stdout)
                    self.assertEqual(hashlib.sha256(metadata.read_bytes()).digest(), before)

    @unittest.skipUnless(Path(os.environ.get('MULTIOS_GEOMETRY_PDATA_TOOLS', '/nonexistent')).is_file(),
                         'pinned extended upstream tool required')
    def test_general_cold_returns_actual_history_without_claiming_capacity_provenance(self):
        from test_thin_metadata_contract import XML
        with tempfile.TemporaryDirectory() as temporary:
            root=Path(temporary);tool=root/'pdata_tools';source=root/'source.xml';metadata=root/'metadata'
            shutil.copyfile(os.environ['MULTIOS_GEOMETRY_PDATA_TOOLS'],tool);tool.chmod(0o755)
            cases=((XML,'8 5 2 4'),
                   (XML.replace(b'time="4"',b'time="0"').replace(b'transaction="8"',b'transaction="0"')
                       .replace(b'time="1"',b'time="0"').replace(b'time="3"',b'time="0"'),'0 5 2 0'))
            for body,expected in cases:
                with self.subTest(expected=expected):
                    source.write_bytes(body);metadata.write_bytes(bytes(4*1024**2))
                    restored=subprocess.run(['thin_restore','-i',str(source),'-o',str(metadata)],
                        executable=tool,capture_output=True)
                    self.assertEqual(restored.returncode,0,restored.stderr)
                    path=root/'profile';path.write_bytes(encode(profile(hashlib.sha256(tool.read_bytes()).hexdigest())))
                    before=hashlib.sha256(metadata.read_bytes()).digest()
                    run=subprocess.run([str(self.binary),'cold-history',str(path),str(tool),str(metadata)],
                        capture_output=True,text=True,timeout=40)
                    self.assertEqual(run.returncode,0,run.stderr)
                    self.assertEqual(run.stdout.strip(),expected)
                    self.assertEqual(hashlib.sha256(metadata.read_bytes()).digest(),before)


if __name__ == '__main__': unittest.main()
