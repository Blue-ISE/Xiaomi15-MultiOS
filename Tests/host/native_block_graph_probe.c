/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define _GNU_SOURCE
#include "block_graph.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/sysmacros.h>

int main(int argc,char **argv) {
    if (argc!=2) return 64;
    struct multios_block_snapshot *s=calloc(1,sizeof(*s));
    if (!s) return 65;
    s->count=6;
    struct multios_block_node *n=s->nodes;
    n[0]=(struct multios_block_node){.dev=makedev(7,4),.kind=MULTIOS_BLOCK_DISK,.sectors512=524288,.logical_bytes=4096};
    strcpy(n[0].name,"loop4");
    for (unsigned i=1;i<4;i++) {
        n[i]=(struct multios_block_node){.dev=makedev(259,i-1),.parent=n[0].dev,.kind=MULTIOS_BLOCK_PARTITION,.logical_bytes=4096};
        snprintf(n[i].name,sizeof(n[i].name),"loop4p%u",i);
        snprintf(n[i].partuuid,sizeof(n[i].partuuid),"11111111-2222-4333-8444-55555555550%u",i);
    }
    n[1].start512=2048;n[1].sectors512=32768;strcpy(n[1].partname,"p20_meta");
    n[2].start512=34816;n[2].sectors512=196608;strcpy(n[2].partname,"p20_data");
    n[3].start512=231424;n[3].sectors512=65536;strcpy(n[3].partname,"p20_super");
    n[4]=(struct multios_block_node){.dev=makedev(253,0),.kind=MULTIOS_BLOCK_DM,.sectors512=65536,.logical_bytes=4096,.active=1,.read_only=1,.ndeps=1,.deps={n[3].dev}};
    strcpy(n[4].name,"android-super");
    n[5]=(struct multios_block_node){.dev=makedev(253,1),.kind=MULTIOS_BLOCK_DM,.sectors512=16384,.logical_bytes=4096,.active=1,.read_only=1,.ndeps=1,.deps={n[4].dev}};
    strcpy(n[5].name,"system_a");
    struct multios_block_role roles[2]={0};
    for (unsigned i=0;i<2;i++) {
        roles[i]=(struct multios_block_role){.dev=n[i+1].dev,.parent=n[0].dev,.parent_sectors512=n[0].sectors512,
            .start512=n[i+1].start512,.sectors512=n[i+1].sectors512,.logical_bytes=4096};
        strcpy(roles[i].partuuid,n[i+1].partuuid);strcpy(roles[i].partname,n[i+1].partname);
    }
    const char *mode=argv[1];
    if (!strcmp(mode,"meta-used")) n[4].deps[0]=n[1].dev;
    else if (!strcmp(mode,"data-used") || !strcmp(mode,"transitive")) n[4].deps[0]=n[2].dev;
    else if (!strcmp(mode,"whole-disk")) n[4].deps[0]=n[0].dev;
    else if (!strcmp(mode,"mounted")) n[1].mounted=1;
    else if (!strcmp(mode,"mounted-alias")) { n[6]=n[1];n[6].dev=makedev(259,9);n[6].mounted=1;n[6].start512+=8;s->count=7; }
    else if (!strcmp(mode,"wrong-uuid")) roles[0].partuuid[35]='9';
    else if (!strcmp(mode,"wrong-unit")) roles[0].sectors512/=8;
    else if (!strcmp(mode,"overlap")) { n[2].start512=n[1].start512;roles[1].start512=n[2].start512; }
    else if (!strcmp(mode,"unknown-dep")) n[4].deps[0]=makedev(253,99);
    else if (!strcmp(mode,"cycle")) n[4].deps[0]=n[5].dev;
    else if (!strcmp(mode,"duplicate-dev")) n[5].dev=n[4].dev;
    else if (!strcmp(mode,"duplicate-name")) strcpy(n[5].name,n[4].name);
    else if (!strcmp(mode,"duplicate-uuid")) strcpy(n[3].partuuid,n[1].partuuid);
    else if (!strcmp(mode,"bad-role-string")) memset(roles[1].partuuid,'X',sizeof(roles[1].partuuid));
    else if (!strcmp(mode,"opaque-backing")) n[0].opaque_backing=1;
    else if (!strcmp(mode,"reserved")) strcpy(n[4].name,"multios_pool");
    else if (!strcmp(mode,"inactive")) n[4].inactive=1;
    else if (!strcmp(mode,"suspended")) n[4].suspended=1;
    else if (!strcmp(mode,"overflow")) { n[1].start512=UINT64_MAX-3;n[1].sectors512=16; }
    else if (!strcmp(mode,"logical-mismatch")) { n[1].logical_bytes=512;roles[0].logical_bytes=512; }
    else if (!strcmp(mode,"same-role")) roles[1]=roles[0];
    else if (!strcmp(mode,"missing")) s->count=1;
    else if (!strcmp(mode,"unterminated")) memset(n[4].name,'X',sizeof(n[4].name));
    else if (!strcmp(mode,"zero-uuid")) { strcpy(roles[0].partuuid,"00000000-0000-0000-0000-000000000000");strcpy(n[1].partuuid,roles[0].partuuid); }
    else if (!strcmp(mode,"self-parent")) n[1].parent=n[1].dev;
    else if (!strncmp(mode,"loop-",5)) {
        n[6]=(struct multios_block_node){.dev=makedev(7,8),.kind=MULTIOS_BLOCK_LOOP,.sectors512=8192,
            .logical_bytes=512,.read_only=1,.ndeps=1,.deps={n[4].dev},.backing_inode=42,.loop_flags=1};
        strcpy(n[6].name,"loop1");n[6].mounted=1;s->count=7;
        if (!strcmp(mode,"loop-good")) { }
        else if (!strcmp(mode,"loop-protected")) n[6].deps[0]=n[1].dev;
        else if (!strcmp(mode,"loop-transitive")) { n[6].deps[0]=n[2].dev;n[5].deps[0]=n[6].dev; }
        else if (!strcmp(mode,"loop-writable")) n[6].read_only=0;
        else if (!strcmp(mode,"loop-unknown")) n[6].deps[0]=makedev(253,99);
        else if (!strcmp(mode,"loop-no-inode")) n[6].backing_inode=0;
        else if (!strcmp(mode,"loop-cycle")) n[6].deps[0]=n[6].dev;
        else { free(s);return 64; }
    }
    else if (!strncmp(mode,"empty-",6)) {
        n[6]=(struct multios_block_node){.dev=makedev(253,6),.kind=MULTIOS_BLOCK_DM,.logical_bytes=4096,.inactive=1};
        strcpy(n[6].name,"com.android.adbd");s->count=7;
        if (!strcmp(mode,"empty-good")) { }
        else if (!strcmp(mode,"empty-active")) n[6].active=1;
        else if (!strcmp(mode,"empty-mounted")) n[6].mounted=1;
        else if (!strcmp(mode,"empty-suspended")) n[6].suspended=1;
        else if (!strcmp(mode,"empty-backed")) { n[6].ndeps=1;n[6].deps[0]=n[1].dev; }
        else if (!strcmp(mode,"empty-reserved")) strcpy(n[6].name,"multios_pool");
        else if (!strcmp(mode,"empty-referenced")) n[4].deps[0]=n[6].dev;
        else if (!strcmp(mode,"empty-raw")) n[6].kind=MULTIOS_BLOCK_DISK;
        else { free(s);return 64; }
    }
    else if (strcmp(mode,"good")) { free(s);return 64; }
    char why[192];unsigned unrelated=0;
    int rc=multios_block_audit(s,roles,&unrelated,why,sizeof(why));
    printf("accepted=%d unrelated=%u reason=%s\n",rc==0,unrelated,why);
    free(s);return 0;
}
