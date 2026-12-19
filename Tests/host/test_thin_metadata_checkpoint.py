# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Compile real fixed/patched kernel functions; stubs bound external effects only.

This is a local control-flow/failure test, not a btree or kernel runtime proof.
"""
from pathlib import Path
import hashlib
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SNAPSHOT = ROOT / 'local-fixtures/kernel'
PATCH = ROOT / 'BuildSystem/build_os4/patches/P16-0002-thin-metadata-checkpoint.patch'


def function(source, signature):
    begin = source.index(signature)
    opening = source.index('{', begin)
    while ';' in source[begin:opening]:
        begin = source.index(signature, begin + len(signature))
        opening = source.index('{', begin)
    end, depth = opening + 1, 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[begin:end]


TM_PRELUDE = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef uint64_t dm_block_t;
struct hlist_node {int unused;};
struct hlist_head {struct hlist_node *first;};
struct shadow_info {struct hlist_node hlist;dm_block_t where;};
struct dm_block {dm_block_t where;};
struct dm_block_manager {int unused;};
struct dm_space_map {int unused;};
struct dm_block_validator {int unused;};
struct dm_transaction_manager {int is_clone,shadow_error;struct dm_block_manager *bm;
struct dm_space_map *sm;int lock;struct hlist_head buckets[256];};
#define DM_HASH_MASK 255
#define GFP_NOIO 0
#define spin_lock(p) ((void)(p))
#define spin_unlock(p) ((void)(p))
static int fail_memory, mutations, locks, frees, decrements, known_shadow, shared,sm_error,shadow_error;
static struct dm_block block={19};
static void *test_kmalloc(size_t n,int flags){(void)flags;return fail_memory?NULL:malloc(n);}
#define kmalloc test_kmalloc
static void kfree(void*p){if(p)frees++;free(p);}
static unsigned dm_hash_block(dm_block_t b,unsigned mask){return b&mask;}
static void hlist_add_head(struct hlist_node*n,struct hlist_head*h){h->first=n;}
static int dm_sm_new_block(struct dm_space_map*s,dm_block_t*b){(void)s;mutations++;*b=19;return sm_error;}
static int dm_sm_dec_block(struct dm_space_map*s,dm_block_t b){(void)s;(void)b;decrements++;return 0;}
static int lock_error;
static int dm_bm_write_lock_zero(struct dm_block_manager*bm,dm_block_t b,
struct dm_block_validator*v,struct dm_block**r){(void)bm;(void)b;(void)v;if(lock_error)return lock_error;locks++;*r=&block;return 0;}
static int dm_bm_write_lock(struct dm_block_manager*bm,dm_block_t b,
struct dm_block_validator*v,struct dm_block**r){return dm_bm_write_lock_zero(bm,b,v,r);}
static int dm_sm_count_is_more_than_one(struct dm_space_map*s,dm_block_t b,int*r){(void)s;(void)b;*r=shared;return 0;}
static int is_shadow(struct dm_transaction_manager*t,dm_block_t b){(void)t;(void)b;return known_shadow;}
static int __shadow_block(struct dm_transaction_manager*t,dm_block_t b,
struct dm_block_validator*v,struct dm_block**r){(void)t;(void)b;(void)v;mutations++;*r=&block;return shadow_error;}
static dm_block_t dm_block_location(struct dm_block*b){return b->where;}
static int sm_commits,flushes;
static int dm_sm_commit(struct dm_space_map*s){(void)s;sm_commits++;return 0;}
static int dm_bm_flush(struct dm_block_manager*b){(void)b;flushes++;return 0;}
'''

TM_MAIN = r'''
int main(int argc,char**argv){
assert(argc==2);int which=atoi(argv[1]);struct dm_transaction_manager tm={0};
struct dm_block *result=NULL;int inc=0,r;
if(which==0||which==1){fail_memory=1;
r=which?dm_tm_shadow_block(&tm,3,NULL,&result,&inc):dm_tm_new_block(&tm,NULL,&result);
assert(r==-ENOMEM);assert(mutations==0);assert(result==NULL);}
else if(which==2){tm.is_clone=1;fail_memory=1;
assert(dm_tm_new_block(&tm,NULL,&result)==-EWOULDBLOCK);
assert(dm_tm_shadow_block(&tm,3,NULL,&result,&inc)==-EWOULDBLOCK);assert(!mutations);}
else if(which==3){known_shadow=1;fail_memory=1;
assert(dm_tm_shadow_block(&tm,3,NULL,&result,&inc)==0);assert(!mutations);assert(locks==1);}
else if(which==4){r=dm_tm_new_block(&tm,NULL,&result);assert(!r);assert(mutations==1);assert(tm.buckets[19].first);}
else if(which==5){r=dm_tm_shadow_block(&tm,3,NULL,&result,&inc);assert(!r);assert(mutations==1);assert(tm.buckets[19].first);}
else if(which==6){lock_error=-EIO;r=dm_tm_new_block(&tm,NULL,&result);assert(r==-EIO);assert(frees==1);assert(decrements==1);}
else if(which==7){sm_error=-EIO;r=dm_tm_new_block(&tm,NULL,&result);assert(r==-EIO);assert(frees==1);assert(!locks);}
else if(which==8){shadow_error=-EIO;r=dm_tm_shadow_block(&tm,3,NULL,&result,&inc);assert(r==-EIO);assert(frees==1);assert(!tm.buckets[19].first);}
else if(which==9||which==10){fail_memory=1;
/* A void callback may discard this result. Successful subsequent allocation
 * must not erase the failure before the transaction's pre-commit. */
if(which==9)(void)dm_tm_new_block(&tm,NULL,&result);
else (void)dm_tm_shadow_block(&tm,3,NULL,&result,&inc);
fail_memory=0;assert(dm_tm_new_block(&tm,NULL,&result)==0);
assert(dm_tm_pre_commit(&tm)==-ENOMEM);assert(!sm_commits);assert(!flushes);}
else if(which==11){assert(dm_tm_pre_commit(&tm)==0);assert(sm_commits==1);assert(flushes==1);}
else if(which==12){tm.is_clone=1;tm.shadow_error=-ENOMEM;
assert(dm_tm_pre_commit(&tm)==-EWOULDBLOCK);assert(!sm_commits);assert(!flushes);}
else return 2;return 0;}
'''

THIN_PRELUDE = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdbool.h>
typedef uint64_t dm_block_t;
enum pool_mode {PM_WRITE,PM_OUT_OF_DATA_SPACE,PM_OUT_OF_METADATA_SPACE,PM_READ_ONLY,PM_FAIL};
struct pool {void*pmd;int mapping_pool;enum pool_mode mode;};
struct thin_c {struct pool*pool;void*td;};
struct bio {int unused;};
struct dm_bio_prison_cell {struct bio*holder;struct{dm_block_t block_begin,block_end;}key;};
struct dm_thin_new_mapping {struct thin_c*tc;struct bio*bio;int status;struct dm_bio_prison_cell*cell;dm_block_t virt_begin,data_block;int list;};
static dm_block_t free_now=1,free_after=8;
static int queries,commits,operations,errors,completed,cell_errors,released,frees;
static int query_error,commit_error;
static enum pool_mode get_pool_mode(struct pool*p){return p->mode;}
static int dm_pool_get_free_metadata_block_count(void*p,dm_block_t*n){(void)p;queries++;if(query_error)return query_error;*n=free_now;return 0;}
/* Match commit's ownership of failure handling and its no-space mode change.
 * Independent real-function evidence is in checkpoint-review/probe.py. */
static void metadata_operation_failed(struct pool*p,const char*op,int r){(void)op;(void)r;errors++;p->mode=p->mode>=PM_OUT_OF_METADATA_SPACE?PM_FAIL:PM_READ_ONLY;}
static int commit(struct pool*p){commits++;if(commit_error){metadata_operation_failed(p,"commit",commit_error);return commit_error;}free_now=free_after;if(!free_now)p->mode=PM_OUT_OF_METADATA_SPACE;return 0;}
static int dm_thin_insert_block(void*td,dm_block_t a,dm_block_t b){(void)td;(void)a;(void)b;operations++;return 0;}
static int dm_thin_remove_range(void*td,dm_block_t a,dm_block_t b){return dm_thin_insert_block(td,a,b);}
static void cell_error(struct pool*p,struct dm_bio_prison_cell*c){(void)p;(void)c;cell_errors++;}
static void cell_defer_no_holder(struct thin_c*t,struct dm_bio_prison_cell*c){(void)t;(void)c;released++;}
static void bio_io_error(struct bio*b){(void)b;cell_errors++;}
static void bio_endio(struct bio*b){(void)b;completed++;}
static void inc_remap_and_issue_cell(struct thin_c*t,struct dm_bio_prison_cell*c,dm_block_t b){(void)t;(void)c;(void)b;completed++;}
static void complete_overwrite_bio(struct thin_c*t,struct bio*b){(void)t;(void)b;}
static void inc_all_io_entry(struct pool*p,struct bio*b){(void)p;(void)b;}
static void remap_and_issue(struct thin_c*t,struct bio*b,dm_block_t a){(void)t;(void)b;(void)a;}
static void list_del(int*l){(void)l;released++;}
static void mempool_free(void*m,int*p){(void)m;(void)p;frees++;}
'''

THIN_MAIN = r'''
int main(int argc,char**argv){assert(argc==3);int which=atoi(argv[1]),discard=atoi(argv[2]);
struct pool p={0};struct thin_c tc={&p,0};struct bio b={0};
struct dm_bio_prison_cell cell={0};struct dm_thin_new_mapping m={.tc=&tc,.bio=&b,.cell=&cell};
if(which==1)free_now=0;
if(which==2){free_now=0;free_after=0;}
if(which==3)query_error=-EIO;
if(which==4){free_now=0;commit_error=-EIO;}
if(which==5)p.mode=PM_READ_ONLY;
if(which==6){assert(!discard);m.status=-EIO;}
if(discard)process_prepared_discard_no_passdown(&m);else process_prepared_mapping(&m);
if(which==0){assert(queries==1);assert(!commits);assert(operations==1);assert(completed==1);}
else if(which==1){assert(queries==2);assert(commits==1);assert(operations==1);assert(completed==1);}
else if(which==2){assert(queries>=1&&queries<=2);assert(commits==1);assert(!operations);assert(cell_errors==1);assert(!errors);assert(p.mode==PM_OUT_OF_METADATA_SPACE);}
else if(which==3){assert(queries==1);assert(!commits);assert(!operations);assert(cell_errors==1);}
else if(which==4){assert(queries==1);assert(commits==1);assert(!operations);assert(cell_errors==1);assert(errors==1);assert(p.mode==PM_READ_ONLY);}
else if(which==5){assert(!queries);assert(!commits);assert(!operations);assert(cell_errors==1);assert(!errors);assert(p.mode==PM_READ_ONLY);}
else if(which==6){assert(!queries);assert(!commits);assert(!operations);assert(cell_errors==1);}
else return 2;assert(frees==1);return 0;}
'''


@unittest.skipUnless(SNAPSHOT.is_dir(), 'external kernel source fixture required')
@unittest.skipUnless(os.name == 'posix' and shutil.which('cc') and shutil.which('patch'),
                     'requires Linux/WSL cc and GNU patch; run directly in WSL')
class MetadataCheckpointTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = tempfile.TemporaryDirectory(prefix='multios-checkpoint-')
        cls.root = Path(cls.folder.name)
        cls.thin = (SNAPSHOT/'drivers-md-dm-thin.c').read_text()
        cls.tm = (SNAPSHOT/'drivers-md-persistent-data-dm-transaction-manager.c').read_text()
        assert hashlib.sha256(cls.thin.encode()).hexdigest() == '0f05129cd72b51425eeb8e3647a7ad90682bb6d3c01e6eb3cf0b7629d17dbfc9'
        assert hashlib.sha256(cls.tm.encode()).hexdigest() == '98ff44518fdf11f914a6670bd9389d2767ccb2ea853140f05dd7ed47f0171552'
        for relative, body in [('drivers/md/dm-thin.c',cls.thin),('drivers/md/persistent-data/dm-transaction-manager.c',cls.tm)]:
            p=cls.root/relative;p.parent.mkdir(parents=True,exist_ok=True);p.write_text(body)
        if PATCH.exists():
            p=subprocess.run(['patch','-p1','--fuzz=0','-i',str(PATCH)],cwd=cls.root,capture_output=True)
            assert p.returncode==0,(p.stdout,p.stderr)
            cls.thin=(cls.root/'drivers/md/dm-thin.c').read_text()
            cls.tm=(cls.root/'drivers/md/persistent-data/dm-transaction-manager.c').read_text()
        funcs='\n'.join(function(cls.tm,sig) for sig in ['static void insert_shadow(', 'int dm_tm_pre_commit(', 'int dm_tm_new_block(', 'int dm_tm_shadow_block('])
        cls.compile('tm',TM_PRELUDE+funcs+TM_MAIN)
        # Keep the actual void callback and disk-space-map decrement. Only its
        # low-level bitmap I/O boundary is replaced with a real TM shadow call.
        disk=(SNAPSHOT/'drivers-md-persistent-data-dm-space-map-disk.c').read_text()
        meta=(SNAPSHOT/'drivers-md-dm-thin-metadata.c').read_text()
        callback=r'''
#include <stddef.h>
#include <stdbool.h>
typedef uint64_t __le64;
#define le64_to_cpu(x) (x)
#define container_of(p,t,m) ((t*)((char*)(p)-offsetof(t,m)))
struct ll_disk {struct dm_transaction_manager *tm;};
struct sm_disk {struct dm_space_map sm;struct ll_disk ll,old_ll;
dm_block_t begin,nr_allocated_this_transaction;};
static int low_level_error;
static int sm_ll_dec(struct ll_disk *ll,dm_block_t b,dm_block_t e,int32_t*n){
(void)e;struct dm_block *result=NULL;int inc=0;
low_level_error=dm_tm_shadow_block(ll->tm,b,NULL,&result,&inc);
if(!low_level_error)*n=-1;return low_level_error;}
'''
        callback+=function(disk,'static int sm_disk_dec_blocks(')
        callback+=r'''
static int dm_sm_dec_blocks(struct dm_space_map*s,dm_block_t b,dm_block_t e){
return sm_disk_dec_blocks(s,b,e);}
typedef int (*run_fn)(struct dm_space_map*,dm_block_t,dm_block_t);
'''
        callback+='\n'.join(function(meta,sig) for sig in ['static void unpack_block_time(',
            'static void with_runs(', 'static void data_block_dec('])
        callback+=r'''
int main(void){struct dm_transaction_manager tm={0};
struct sm_disk data={.ll={.tm=&tm}};__le64 value=(uint64_t)13<<24;
fail_memory=1;data_block_dec(&data.sm,&value,1);
assert(low_level_error==-ENOMEM);assert(!mutations);
fail_memory=0;assert(dm_tm_pre_commit(&tm)==-ENOMEM);
assert(!sm_commits);assert(!flushes);return 0;}
'''
        cls.compile('callback',TM_PRELUDE+funcs+callback)
        helper=''
        if 'static int ensure_metadata_space_for_mapping(' in cls.thin:
            helper=function(cls.thin,'static int ensure_metadata_space_for_mapping(')
        funcs='\n'.join(function(cls.thin,sig) for sig in ['static void process_prepared_mapping(', 'static void process_prepared_discard_no_passdown('])
        cls.compile('thin',THIN_PRELUDE+helper+funcs+THIN_MAIN)

    @classmethod
    def compile(cls,name,body):
        path=cls.root/(name+'.c');path.write_text(body)
        p=subprocess.run(['cc','-std=gnu11','-Werror=implicit-function-declaration','-o',str(cls.root/name),str(path)],capture_output=True)
        assert p.returncode==0,(p.stdout,p.stderr)

    @classmethod
    def tearDownClass(cls):cls.folder.cleanup()

    def execute(self,name,*args):
        result=subprocess.run([str(self.root/name),*map(str,args)],capture_output=True)
        self.assertEqual(result.returncode,0,result.stderr.decode(errors='replace'))

    def test_shadow_memory_failure_before_new_metadata(self):self.execute('tm',0)
    def test_shadow_memory_failure_before_copy_metadata(self):self.execute('tm',1)
    def test_tm_clone_keeps_wouldblock(self):self.execute('tm',2)
    def test_existing_shadow_fast_path_needs_no_allocation(self):self.execute('tm',3)
    def test_new_block_registers_once(self):self.execute('tm',4)
    def test_copied_block_registers_once(self):self.execute('tm',5)
    def test_new_block_lock_error_frees_shadow_node(self):self.execute('tm',6)
    def test_new_block_space_map_error_frees_shadow_node(self):self.execute('tm',7)
    def test_copy_error_frees_shadow_node(self):self.execute('tm',8)
    def test_ignored_new_allocation_enomem_still_rejects_commit(self):self.execute('tm',9)
    def test_ignored_shadow_enomem_still_rejects_commit(self):self.execute('tm',10)
    def test_successful_transaction_precommit_is_unchanged(self):self.execute('tm',11)
    def test_clone_precommit_keeps_wouldblock(self):self.execute('tm',12)
    def test_void_data_refcount_callback_cannot_commit_lost_enomem(self):self.execute('callback')
    def test_mapping_checkpoint(self):
        for scenario in range(7):
            with self.subTest(scenario=scenario):self.execute('thin',scenario,0)
    def test_discard_checkpoint(self):
        for scenario in range(6):
            with self.subTest(scenario=scenario):self.execute('thin',scenario,1)


if __name__=='__main__':unittest.main()
