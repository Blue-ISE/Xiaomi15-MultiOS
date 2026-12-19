# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

import ctypes as C
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest
import zlib

ROOT=Path(__file__).resolve().parents[2]
class Expected(C.Structure):
    _fields_=[('operation',C.c_uint32),('config_id',C.c_char*37),('profile_sha256',C.c_char*65)]
class Event(C.Structure):
    _fields_=[('step',C.c_uint32),('role',C.c_uint32),('dev',C.c_uint64),('event_nr',C.c_uint32),('error',C.c_uint32)]
class Status(C.Structure):
    _fields_=[('seq',C.c_uint64),('step',C.c_uint32),('next_step',C.c_uint32),('ack_mask',C.c_uint32),('intent_mask',C.c_uint32),
        ('created_dev',C.c_uint64*2),('reopened',C.c_uint32),('startup_ready',C.c_uint32)]
class View(C.Structure):
    _fields_=[('dev',C.c_uint64)]+[(s,C.c_uint32) for s in ('present','active','inactive','suspended','targets','open_count','event_nr')]+[('name',C.c_char*128),('uuid',C.c_char*129)]
class Association(C.Structure):
    _fields_=[('association',C.c_uint32),('cleanup_candidate',C.c_uint32),('preserve',C.c_uint32),('startup_ready',C.c_uint32)]

@unittest.skipUnless(os.name=='posix' and shutil.which('cc'),'ordinary Linux C/POSIX tests required')
class ActivationTxnTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build=tempfile.TemporaryDirectory();native=ROOT/'MultiOS/storage/native'
        so=Path(cls.build.name)/'txn.so'
        run=subprocess.run(['cc','-std=c11','-O2','-Wall','-Wextra','-Werror','-fPIC','-shared','-DMULTIOS_TXN_HOST_FIXTURE',
            '-I',str(native),*[str(native/x) for x in ('activation_txn.c','txn_hash.c','dm_partial.c')],'-o',str(so)],capture_output=True,text=True)
        if run.returncode:raise AssertionError(run.stderr)
        cls.lib=C.CDLL(str(so));ctx=C.POINTER(C.c_void_p)
        cls.lib.multios_txn_acquire_fixture.argtypes=[C.c_int,C.POINTER(Expected),ctx,C.c_char_p,C.c_size_t]
        cls.lib.multios_txn_advance.argtypes=[C.c_void_p,C.POINTER(Event),C.c_char_p,C.c_size_t]
        cls.lib.multios_txn_status.argtypes=[C.c_void_p,C.POINTER(Status),C.c_char_p,C.c_size_t]
        cls.lib.multios_txn_identity.argtypes=[C.c_void_p,C.c_uint32,C.c_char_p,C.c_size_t,C.c_char_p,C.c_size_t,C.c_char_p,C.c_size_t]
        cls.lib.multios_txn_observe.argtypes=[C.c_void_p,C.c_uint32,C.POINTER(View),C.POINTER(View),C.POINTER(Association),C.c_char_p,C.c_size_t]
        cls.lib.multios_txn_close.argtypes=[C.c_void_p]
        cls.lib.multios_txn_sha256.argtypes=[C.c_void_p,C.c_size_t,C.c_void_p]
    @classmethod
    def tearDownClass(cls):cls.build.cleanup()
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory(prefix='multios-p24-');self.parent=Path(self.tmp.name);os.chmod(self.parent,0o700)
        self.fd=os.open(self.parent,os.O_RDONLY|os.O_DIRECTORY);self.handles=[];self.why=C.create_string_buffer(192)
        self.expected=Expected(1,b'11111111-2222-4333-8444-555555555501',b'a'*64)
    def tearDown(self):
        for handle in self.handles:self.lib.multios_txn_close(handle)
        os.close(self.fd);self.tmp.cleanup()
    def acquire(self,expected=None,success=True):
        ctx=C.c_void_p();rc=self.lib.multios_txn_acquire_fixture(self.fd,C.byref(expected or self.expected),C.byref(ctx),self.why,192)
        if success:self.assertEqual(rc,0,self.why.value);self.handles.append(ctx)
        else:self.assertNotEqual(rc,0);self.assertFalse(ctx.value)
        return ctx
    def close(self,ctx):self.lib.multios_txn_close(ctx);self.handles.remove(ctx)
    def advance(self,ctx,step,success=True):
        role=0 if step in (1,14,15) else 1 if step<8 else 2
        dev=0 if step in (1,2,8,14,15) else os.makedev(254,5 if role==1 else 6)
        event=Event(step,role,dev,0,77 if step==15 else 0)
        rc=self.lib.multios_txn_advance(ctx,C.byref(event),self.why,192)
        self.assertEqual(rc==0,success,self.why.value)
    def status(self,ctx):
        s=Status();self.assertEqual(self.lib.multios_txn_status(ctx,C.byref(s),self.why,192),0,self.why.value);self.assertEqual(s.startup_ready,0);return s
    @property
    def directory(self):return self.parent/'multios-txn'
    def test_sha256_independent_vectors(self):
        for n in (0,1,3,55,56,63,64,65,255,256,320,1280):
            data=bytes((i*37+11)%256 for i in range(n));out=(C.c_ubyte*32)();source=C.create_string_buffer(data)
            self.lib.multios_txn_sha256(source,len(data),out);self.assertEqual(bytes(out),hashlib.sha256(data).digest())
    def test_order_resume_terminal_and_global_lock(self):
        c=self.acquire();self.acquire(success=False);self.advance(c,3,False)
        for step in range(1,15):self.advance(c,step)
        s=self.status(c);self.assertEqual((s.seq,s.step,s.ack_mask,s.next_step),(14,14,3,0));self.advance(c,15,False)
        self.close(c);c=self.acquire();self.assertEqual(self.status(c).reopened,1)
        wrong=Expected(1,b'11111111-2222-4333-8444-555555555502',b'a'*64);self.close(c);self.acquire(wrong,False)
    def test_header_boot_and_profile_mismatch_preserve_bytes(self):
        c=self.acquire();self.close(c);p=self.directory/'activation.journal';original=p.read_bytes()
        wrong=Expected(1,self.expected.config_id,b'b'*64);self.acquire(wrong,False);self.assertEqual(p.read_bytes(),original)
        data=bytearray(original);data[16:52]=b'99999999-2222-4333-8444-555555555501'
        struct.pack_into('<I',data,252,zlib.crc32(data[:252]));p.write_bytes(data)
        self.acquire(success=False);self.assertEqual(p.read_bytes(),data)
    def test_b_operation_names_selected_b_and_cannot_reopen_as_a(self):
        expected=Expected(2,self.expected.config_id,self.expected.profile_sha256)
        c=self.acquire(expected)
        name=C.create_string_buffer(128);uuid=C.create_string_buffer(129)
        self.assertEqual(self.lib.multios_txn_identity(c,2,name,128,uuid,129,self.why,192),0,self.why.value)
        self.assertEqual(name.value,b'multios-data-b')
        self.assertTrue(uuid.value.endswith(b'-b'))
        self.close(c)
        before=(self.directory/'activation.journal').read_bytes()
        self.acquire(self.expected,False)
        self.assertEqual((self.directory/'activation.journal').read_bytes(),before)
    def test_torn_tail_crc_and_valid_suffix_rollback_refused(self):
        c=self.acquire();self.advance(c,1);self.advance(c,2);self.close(c);p=self.directory/'activation.journal';original=p.read_bytes()
        for changed in (original+b'x',original[:-64],original[:100],original[:270]+b'X'+original[271:]):
            with self.subTest(bytes=len(changed)):
                p.write_bytes(changed);self.acquire(success=False);self.assertEqual(p.read_bytes(),changed)
        p.write_bytes(original);c=self.acquire();self.assertEqual(self.status(c).seq,2)
    def test_symlink_hardlink_and_permissions_refused(self):
        c=self.acquire();self.close(c);p=self.directory/'activation.journal';saved=p.read_bytes()
        pinned=os.open(p,os.O_RDONLY);self.addCleanup(os.close,pinned) # prevent inode reuse in this replacement test
        target=self.parent/'sentinel';target.write_bytes(b'unchanged');os.chmod(target,0o600)
        p.unlink();p.symlink_to(target);self.acquire(success=False);self.assertEqual(target.read_bytes(),b'unchanged');p.unlink()
        os.link(target,p);self.acquire(success=False);self.assertEqual(target.read_bytes(),b'unchanged');p.unlink()
        p.write_bytes(saved);os.chmod(p,0o600);self.acquire(success=False) # copied inode cannot impersonate original
    def test_live_journal_replacement_and_abort_latch(self):
        c=self.acquire();p=self.directory/'activation.journal';saved=p.read_bytes();p.unlink();p.write_bytes(saved);os.chmod(p,0o600)
        self.advance(c,1,False);self.close(c);self.acquire(success=False)
    def test_abort_and_unsupported_operation_preserve_state(self):
        bad=Expected(3,self.expected.config_id,self.expected.profile_sha256);self.acquire(bad,False)
        self.assertFalse(self.directory.exists());c=self.acquire();self.advance(c,1);self.advance(c,15)
        self.assertEqual((self.status(c).step,self.status(c).next_step),(15,0));self.advance(c,2,False)
    def test_replaced_lock_and_unknown_file_fail_closed(self):
        c=self.acquire();lock=self.directory/'control.lock';lock.unlink();lock.touch(mode=0o600)
        self.advance(c,1,False);self.close(c);self.acquire(success=False)
    def test_runtime_permissions_unknown_entries_and_incomplete_commit(self):
        c=self.acquire();self.close(c);p=self.directory/'activation.journal'
        os.chmod(p,0o640);self.acquire(success=False);os.chmod(p,0o600)
        unknown=self.directory/'unrelated';unknown.write_bytes(b'preserve');self.acquire(success=False);self.assertEqual(unknown.read_bytes(),b'preserve');unknown.unlink()
        pending=self.directory/'commit.next';pending.write_bytes(b'torn');os.chmod(pending,0o600);self.acquire(success=False);self.assertEqual(pending.read_bytes(),b'torn')
    def test_parent_permission_loss_and_directory_replacement_latch(self):
        c=self.acquire();os.chmod(self.parent,0o777);self.advance(c,1,False);os.chmod(self.parent,0o700);self.advance(c,1,False)
        self.close(c);c=self.acquire();self.directory.rename(self.parent/'old-private');self.directory.mkdir(mode=0o700);self.advance(c,1,False)
    def test_fork_close_does_not_unlock_parent(self):
        c=self.acquire();pid=os.fork()
        if pid==0:
            s=Status();why=C.create_string_buffer(192);rc=self.lib.multios_txn_status(c,C.byref(s),why,192)
            self.lib.multios_txn_close(c);os._exit(0 if rc!=0 else 1)
        _,code=os.waitpid(pid,0);self.assertEqual(code,0);self.acquire(success=False);self.advance(c,1)
    def test_unacknowledged_and_acknowledged_objects_stay_not_ready(self):
        c=self.acquire();self.advance(c,1);self.advance(c,2)
        name=C.create_string_buffer(128);uid=C.create_string_buffer(129)
        self.assertEqual(self.lib.multios_txn_identity(c,1,name,128,uid,129,self.why,192),0,self.why.value)
        v=View();v.present=1;v.dev=os.makedev(254,5);v.name=name.value;v.uuid=uid.value
        a=Association();self.assertEqual(self.lib.multios_txn_observe(c,1,C.byref(v),C.byref(v),C.byref(a),self.why,192),0)
        self.assertEqual((a.association,a.cleanup_candidate,a.preserve,a.startup_ready),(1,0,1,0))
        self.advance(c,3);self.assertEqual(self.lib.multios_txn_observe(c,1,C.byref(v),C.byref(v),C.byref(a),self.why,192),0)
        self.assertEqual((a.association,a.cleanup_candidate,a.preserve,a.startup_ready),(2,1,1,0))
        v.dev+=1;self.lib.multios_txn_observe(c,1,C.byref(v),C.byref(v),C.byref(a),self.why,192);self.assertEqual((a.association,a.cleanup_candidate,a.preserve),(3,0,1))

if __name__=='__main__':unittest.main()
