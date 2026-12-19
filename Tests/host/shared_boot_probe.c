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
#include "shared_boot.h"
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

int main(int argc,char **argv) {
    if (argc!=3) return 2;
    const char *mode=argv[1];
    int dir=open(argv[2],O_DIRECTORY|O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
    if (dir<0) return 3;
    struct multios_production_profile p={0};
    strcpy(p.transaction.config_id,"12345678-1234-1234-1234-123456789abc");
    memset(p.transaction.profile_sha256,'a',64);
    p.transaction.operation=MULTIOS_TXN_ACTIVATE_A;
    p.thin.id_a=1;p.thin.id_b=2;p.thin.data_bytes=128*1048576;
    p.thin.metadata_bytes=64*1048576;p.thin.chunk_sectors=2048;
    p.thin.sectors_a=p.thin.sectors_b=p.thin.data_bytes/512;
    struct multios_production_cold c={.mapped_blocks=48,.mapping_records=4,
        .selected_mapped_blocks=30,.selected_mapping_records=2};
    struct multios_disk_report d={0};d.role_devs[0]=makedev(8,1);d.role_devs[1]=makedev(8,2);
    struct multios_existing_result r={.mappings_verified=1,.last_step=MULTIOS_TXN_VERIFIED};
    r.objects[0].dev=makedev(253,0);r.objects[1].dev=makedev(253,1);
    strcpy(r.objects[0].name,"multios_pool");strcpy(r.objects[1].name,"multios-data-a");
    snprintf(r.objects[0].uuid,sizeof(r.objects[0].uuid),"multios-%s-%032x-pool",p.transaction.config_id,1);
    snprintf(r.objects[1].uuid,sizeof(r.objects[1].uuid),"multios-%s-%032x-a",p.transaction.config_id,1);
    const char *boot="87654321-1234-1234-1234-abcdef012345";
    char current_boot[37],boot_why[256];
    if (!strcmp(mode,"current-boot")) {
        if (multios_shared_current_boot(current_boot,boot_why,sizeof(boot_why))) {
            fprintf(stderr,"%s\n",boot_why);return 5;
        }
        boot=current_boot;
    }
    if (!strcmp(mode,"slot-b")) {
        p.transaction.operation=MULTIOS_TXN_ACTIVATE_B;p.thin.id_a=2;p.thin.id_b=1;
        strcpy(r.objects[1].name,"multios-data-b");r.objects[1].uuid[strlen(r.objects[1].uuid)-1]='b';
    }
    if (!strcmp(mode,"single-id")) p.thin.id_b=0;
    if (!strcmp(mode,"unknown-id")) p.thin.id_b=3;
    if (!strcmp(mode,"duplicate-id")) p.thin.id_b=p.thin.id_a;
    if (!strcmp(mode,"unverified")) r.mappings_verified=0;
    if (!strcmp(mode,"partial-activation")) r.last_step=MULTIOS_TXN_A_RESUMED;
    if (!strcmp(mode,"shared-device")) d.role_devs[0]=r.objects[0].dev;
    if (!strcmp(mode,"wrong-slot")) strcpy(r.objects[1].name,"multios-data-b");
    if (!strcmp(mode,"uuid-nonce")) r.objects[1].uuid[45]='2';
    if (!strcmp(mode,"snapshot")) c.time=1;
    if (!strcmp(mode,"history")) c.transaction=1;
    if (!strcmp(mode,"count-underflow")) c.selected_mapped_blocks=49;
    if (!strcmp(mode,"count-overflow")) c.mapped_blocks=129;
    if (!strcmp(mode,"record-underflow")) c.selected_mapping_records=5;
    if (!strcmp(mode,"bad-boot")) boot="00000000-0000-0000-0000-000000000000";
    if (!strcmp(mode,"unequal-lv")) p.thin.sectors_b--;
    char why[256];struct multios_shared_boot receipt,readback;
    memset(&receipt,0xff,sizeof(receipt));memset(&readback,0xff,sizeof(readback));
    int built=multios_shared_boot_from_cold(&p,&c,&d,&r,boot,&receipt,why,sizeof(why));
    int published=-9,read_rc=-9,second=-9;
    if (!built) {
        published=multios_shared_boot_publish_at(dir,&receipt,why,sizeof(why));
        if (!published) {
            if (!strcmp(mode,"cross-boot")) boot="11111111-1234-1234-1234-abcdef012345";
            if (!strcmp(mode,"wrong-profile")) p.transaction.profile_sha256[0]='b';
            if (!strcmp(mode,"writable") && fchmodat(dir,MULTIOS_SHARED_BOOT_FILE,0644,0)) return 4;
            if (!strcmp(mode,"hardlink") && linkat(dir,MULTIOS_SHARED_BOOT_FILE,dir,"alias",0)) return 4;
            if (!strcmp(mode,"symlink")) {
                if (renameat(dir,MULTIOS_SHARED_BOOT_FILE,dir,"old") ||
                    symlinkat("old",dir,MULTIOS_SHARED_BOOT_FILE)) return 4;
            }
            if (!strcmp(mode,"trailing") || !strcmp(mode,"truncated")) {
                if (fchmodat(dir,MULTIOS_SHARED_BOOT_FILE,0644,0)) return 4;
                int fd=openat(dir,MULTIOS_SHARED_BOOT_FILE,O_WRONLY|O_CLOEXEC);
                if (fd<0) return 4;
                if (!strcmp(mode,"truncated")) { if (ftruncate(fd,32)) return 4; }
                else { lseek(fd,0,SEEK_END);if(write(fd,"garbage\n",8)!=8)return 4; }
                if (fchmod(fd,0444)) return 4;
                close(fd);
            }
            read_rc=multios_shared_boot_read_at(dir,&p,boot,&readback,why,sizeof(why));
            second=multios_shared_boot_publish_at(dir,&receipt,why,sizeof(why));
        }
    }
    printf("{\"built\":%d,\"published\":%d,\"read\":%d,\"second\":%d,\"selected\":%u,\"peer\":%u,"
        "\"peer_bytes\":%"PRIu64",\"invalid_zeroed\":%u}\n",built,published,read_rc,second,
        readback.selected_id,readback.peer_id,readback.peer_mapped_blocks*readback.chunk_sectors*512,
        !readback.pool_dev && !readback.peer_mapped_blocks);
    close(dir);return 0;
}
