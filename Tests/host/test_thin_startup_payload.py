# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Normal startup inputs are derived from a pinned layout and the native grammar."""
from pathlib import Path
import hashlib
import importlib
import json
import os
import shutil
import struct
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[2]


def fixture():
    table=bytearray(128*8)
    roles={}
    for index,(role,name,start,size) in enumerate((
        ('thin_metadata','multios_thin_meta',1024*1024,4*1024**2),
        ('pool_data','multios_pool_data',5*1024**2,64*1024**2),
        ('backup','multios_backup',69*1024**2,8*1024**2),
        ('metadata2','metadata2',77*1024**2,4*1024**2))):
        kind=bytes.fromhex('22'*16);unique=bytes([index+3])*16
        entry=struct.pack('<16s16sQQQ72s',kind,unique,start//4096,(start+size)//4096-1,0,
                          name.encode('utf-16le'))
        table[index*128:(index+1)*128]=entry
        roles[role]=dict(index=index,name=name,start_bytes=start,bytes=size,
            start_lba=start//4096,end_lba=(start+size)//4096-1,
            type_guid_hex=kind.hex(),unique_guid_hex=unique.hex(),attributes=0)
    layout=dict(schema=1,kind='offline-thin-a-layout-proposal',deployable=False,
        identity=dict(canonical_wwid=r't10.vendor  KEEP=\0',wwid_hex=rb't10.vendor  KEEP=\0'.hex(),
            wwid_sha256=hashlib.sha256(rb't10.vendor  KEEP=\0').hexdigest(),lun=0,
            disk_bytes=128*1024**2,logical_block_bytes=4096,disk_guid_hex='11'*16),
        roles=roles,proposed_table_hex=table.hex(),proposed_table_sha256=hashlib.sha256(table).hexdigest(),
        thin_volumes_to_create=['A'],lv_a_virtual_bytes=None)
    return layout


@unittest.skipUnless(os.name=='posix' and shutil.which('cc'), 'Linux host compiler required')
class StartupPayloadTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.module=importlib.import_module('MultiOS.deployment.startup_payload')
        cls.verifier=cls.module.NativeProductionProfile(shutil.which('cc'))
    @classmethod
    def tearDownClass(cls):
        cls.verifier.close()
    def compile(self,layout=None,**changes):
        value=dict(config_id='12345678-1234-1234-1234-123456789abc',
                   lv_a_virtual_bytes=32*1024**2,chunk_sectors=128,low_water_blocks=8)
        value.update(changes)
        raw=(json.dumps(fixture() if layout is None else layout,sort_keys=True)+'\n').encode()
        return self.module.compile_profile(raw,hashlib.sha256(raw).hexdigest(),value,'c'*64,self.verifier)
    def test_native_profile_uses_layout_bytes_and_explicit_independent_lv_quota(self):
        result=self.compile()
        self.assertIn(b'sectors_a=65536\n',result['profile'])
        self.assertIn(b'data_sectors512=131072\n',result['profile'])
        self.assertIn(b'wwid=t10.vendor  KEEP=\\0\n',result['profile'])
        self.assertNotIn(b'dev_t=',result['profile'])
        self.assertFalse(result['manifest']['startup_ready'])
        self.assertEqual(result['manifest']['native_verification']['returncode'],0)
    def test_requires_explicit_quota_and_rejects_unknown_runtime_switches(self):
        for changes in ({'lv_a_virtual_bytes':None},{'lv_a_virtual_bytes':True},
                        {'lv_a_virtual_bytes':80*1024**2},{'id_b':2},
                        {'startup_ready':True},{'data_path':'/dev/sda'}):
            with self.subTest(changes=changes),self.assertRaises(ValueError):
                self.compile(**changes)
    def test_pinned_layout_table_and_role_must_agree(self):
        for mutate in ('table','role','wwid','volumes'):
            value=fixture()
            if mutate=='table':value['proposed_table_sha256']='0'*64
            elif mutate=='role':value['roles']['pool_data']['bytes']+=4096
            elif mutate=='wwid':value['identity']['wwid_hex']='22'
            else:value['thin_volumes_to_create']=['A','B']
            with self.subTest(mutate=mutate),self.assertRaises(ValueError):self.compile(value)
        raw=json.dumps(fixture()).encode()
        with self.assertRaises(ValueError):
            self.module.compile_profile(raw,'0'*64,{},'c'*64,self.verifier)
    def test_native_mapping_budget_rejects_future_cold_start_trap(self):
        value=fixture();data=value['roles']['pool_data'];data['bytes']=128*1024**3
        data['end_lba']=(data['start_bytes']+data['bytes'])//4096-1
        table=bytearray.fromhex(value['proposed_table_hex'])
        struct.pack_into('<Q',table,data['index']*128+40,data['end_lba'])
        # Move both reserved independent roles beyond the enlarged Pool.
        for i,name in enumerate(('backup','metadata2')):
            role=value['roles'][name];role['start_bytes']=data['start_bytes']+data['bytes']+i*8*1024**2
            role['start_lba']=role['start_bytes']//4096
            role['end_lba']=(role['start_bytes']+role['bytes'])//4096-1
            struct.pack_into('<QQ',table,role['index']*128+32,role['start_lba'],role['end_lba'])
        value['identity']['disk_bytes']=256*1024**3
        value['proposed_table_hex']=table.hex();value['proposed_table_sha256']=hashlib.sha256(table).hexdigest()
        with self.assertRaisesRegex(ValueError,'cold mapping budget'):
            self.compile(value,lv_a_virtual_bytes=2000001*65536)
    @unittest.skipUnless((ROOT/"local-fixtures/startup").is_dir(), "external firmware fixture required")
    def test_inert_payload_reuses_fstab_and_gate_without_faking_ready_or_policy(self):
        result=self.compile()
        with tempfile.TemporaryDirectory() as d:
            dest=Path(d)/'payload'
            receipt=self.module.build_candidate(result,
                ROOT/'local-fixtures/startup/vendor-fstab.qcom',
                ROOT/'local-fixtures/startup/fstab.qcom',
                ROOT/'local-fixtures/startup/vendor-init.target.rc',dest)
            self.assertEqual((dest/'thin-a.profile').read_bytes(),result['profile'])
            expected=hashlib.sha256((dest/'vendor-fstab.qcom').read_bytes()).hexdigest().encode()+b'\n'
            self.assertTrue((dest/'thin-a.fstab.sha256').is_file(),'actual generated vendor fstab needs its fixed seal')
            self.assertEqual((dest/'thin-a.fstab.sha256').read_bytes(),expected)
            seal=receipt['image_installation']['thin-a.fstab.sha256']
            self.assertEqual(seal['path'],'/vendor/etc/multios/thin-a.fstab.sha256')
            self.assertEqual((seal['uid'],seal['gid'],seal['mode']),(0,0,'0444'))
            self.assertEqual(receipt['artifact_hashes']['thin-a.fstab.sha256']['sha256'],hashlib.sha256(expected).hexdigest())
            self.assertFalse(receipt['deployable'])
            self.assertFalse(receipt['automatic_init_installation'])
            self.assertIn('capacity_enforcement',receipt['blocked_gates'])
            rc=(dest/'init.multios.services.rc.proposal').read_bytes()
            self.assertEqual(rc.count(b'reboot_on_failure reboot,bootloader'),2)
            self.assertNotIn(b'reboot_on_failure reboot,recovery',rc)
            self.assertEqual(receipt['failure_reboot_target'],'bootloader')
            self.assertIn(b'/vendor/bin/multios-thin-activate-a',rc)
            self.assertNotIn(b'setprop vendor.multios.a.ready 1',rc)
            self.assertEqual(receipt['image_installation']['thin-a.profile']['mode'],'0444')
            with self.assertRaises(FileExistsError):
                self.module.build_candidate(result,
                    ROOT/'local-fixtures/startup/vendor-fstab.qcom',
                    ROOT/'local-fixtures/startup/fstab.qcom',
                    ROOT/'local-fixtures/startup/vendor-init.target.rc',dest)
