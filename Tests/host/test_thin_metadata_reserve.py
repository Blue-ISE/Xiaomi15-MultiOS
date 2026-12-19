# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Exercise the real kernel reserve function and bind its new build marker.

The source is the pinned prior snapshot plus the candidate patches; no phone
access or fake runtime-capacity success is supplied by this test.
"""
from pathlib import Path
import hashlib
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from Tests.host.test_thin_metadata_checkpoint import function

ROOT=Path(__file__).resolve().parents[2]
SNAPSHOT=ROOT/'local-fixtures/kernel'
PATCHES=ROOT/'BuildSystem/build_os4/patches'

@unittest.skipUnless(SNAPSHOT.is_dir(), 'external kernel source fixture required')
@unittest.skipUnless(os.name=='posix' and shutil.which('cc') and shutil.which('patch'),
                     'Linux C compiler and GNU patch required')
class MetadataReserveTests(unittest.TestCase):
    def test_real_kernel_reserve_preserves_small_pools_and_caps_at_32_mib(self):
        raw=(SNAPSHOT/'drivers-md-dm-thin-metadata.c').read_bytes()
        self.assertEqual(hashlib.sha256(raw).hexdigest(),
                         '1606c1622ebe2596b8672c71fd4229edfda14c94d513713d6b76cf8da9f6ad28')
        with tempfile.TemporaryDirectory() as folder:
            tree=Path(folder);drivers=tree/'drivers/md';drivers.mkdir(parents=True)
            (drivers/'dm-thin-metadata.c').write_bytes(raw)
            (drivers/'dm-thin.c').write_bytes((SNAPSHOT/'drivers-md-dm-thin.c').read_bytes())
            for name in ('P16-0003-thin-capacity-marker.patch','P16-0004-thin-metadata-reserve-32m.patch'):
                patch=PATCHES/name
                if patch.exists():
                    r=subprocess.run(['patch','-p1','--fuzz=0','-i',str(patch)],cwd=tree,capture_output=True)
                    self.assertEqual(r.returncode,0,(r.stdout,r.stderr))
            source=(drivers/'dm-thin-metadata.c').read_text()
            code=r'''
#include <assert.h>
#include <stdint.h>
typedef uint64_t dm_block_t;
struct dm_pool_metadata {void *metadata_sm;dm_block_t metadata_reserve;};
static dm_block_t total;
static int query_error;
static int dm_sm_get_nr_blocks(void *sm,dm_block_t *out) {
    (void)sm;*out=total;return query_error;
}
#define DMERR(message) ((void)(message))
#define min(a,b) ((a)<(b)?(a):(b))
#define div_u64(a,b) ((a)/(b))
'''+function(source,'static void __set_metadata_reserve(')+r'''
int main(void) {
    struct dm_pool_metadata p={0};
    const uint64_t sizes[]={0,1,9,10,1024,81919,81920,262144,4194304};
    const uint64_t want[]={0,0,0,1,102,8191,8192,8192,8192};
    for(unsigned i=0;i<sizeof(sizes)/sizeof(sizes[0]);i++) {
        total=sizes[i];__set_metadata_reserve(&p);assert(p.metadata_reserve==want[i]);
    }
    query_error=-5;__set_metadata_reserve(&p);assert(p.metadata_reserve==8192);
    return 0;
}
'''
            c=tree/'reserve.c';c.write_text(code);binary=tree/'reserve'
            r=subprocess.run(['cc','-std=c11','-Wall','-Wextra','-Werror',str(c),'-o',str(binary)],capture_output=True)
            self.assertEqual(r.returncode,0,r.stderr)
            r=subprocess.run([str(binary)],capture_output=True)
            self.assertEqual(r.returncode,0,r.stderr)
            marker=re.search(r'MODULE_VERSION\("([^"]+)"\)',(drivers/'dm-thin.c').read_text())
            self.assertIsNotNone(marker)
            self.assertEqual(marker[1],'1.24.0-multios-cp3')
            header=(ROOT/'MultiOS/storage/native/production_activation.h').read_text()
            self.assertIn('#define MULTIOS_CAPACITY_KERNEL_VERSION "'+marker[1]+'"',header)

if __name__=='__main__':unittest.main()
