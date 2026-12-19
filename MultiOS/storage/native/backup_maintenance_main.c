/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Explicit fixed Backup publication command, never an automatic boot action. */
#define _GNU_SOURCE
#include "backup_installation.h"
#include "backup_export.h"
#include "production_source.h"
#include <fcntl.h>
#include <linux/magic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>
static int stage_directory(char *why,size_t n) {
    int dev=open("/dev",O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);
    struct stat st;struct statfs fs;int stage=-1;
    if (dev<3 || fstat(dev,&st) || fstatfs(dev,&fs) || !S_ISDIR(st.st_mode) ||
        st.st_uid || st.st_gid || (st.st_mode&0022) || (unsigned long)fs.f_type!=TMPFS_MAGIC) goto done;
    /* Existing state is evidence. Never reuse, delete or reconcile it. */
    if (mkdirat(dev,"multios-backup-export",0700)) goto done;
    stage=openat(dev,"multios-backup-export",O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);
    if (stage<3 || fstat(stage,&st) || fstatfs(stage,&fs) || !S_ISDIR(st.st_mode) ||
        st.st_uid || st.st_gid || (st.st_mode&07777)!=0700 || (unsigned long)fs.f_type!=TMPFS_MAGIC) {
        if (stage>=0) close(stage);
        stage=-1;
    }
done:
    if (dev>=0) close(dev);
    if (stage<0) snprintf(why,n,"new fixed private tmpfs export directory unavailable; preserve existing evidence");
    return stage;
}
int main(int argc,char **argv) {
    (void)argv;
    if (argc!=1) { fputs("usage: multios-backup-publish (fixed installed profile only)\n",stderr);return 2; }
    umask(0077);char why[512]="fixed Backup maintenance context unavailable";
    struct multios_backup_installation *installation=NULL;
    struct multios_backup_worker_spec worker;struct multios_production_profile profile;struct multios_disk_report disk;
    int blocks=-1,physical=-1,metadata=-1,backup=-1,stage=-1,rc=1;
    if (getuid() || geteuid()) { snprintf(why,sizeof(why),"root dedicated maintenance process required");goto done; }
    if (multios_backup_installation_open(&installation,why,sizeof(why)) ||
        multios_backup_installation_get_worker(installation,&worker,why,sizeof(why)) ||
        multios_production_profile_read(worker.profile_fd,&profile,why,sizeof(why))) goto done;
    blocks=multios_production_open_blocks(why,sizeof(why));if (blocks<0) goto done;
    physical=multios_production_open_disk(blocks,&profile,&disk,why,sizeof(why));if (physical<0) goto done;
    metadata=multios_production_open_role(blocks,disk.role_devs[0],profile.disk.gpt.roles[0].sectors512*512,
        profile.disk.identity.logical,why,sizeof(why));if (metadata<0) goto done;
    backup=multios_production_open_role(blocks,disk.role_devs[2],profile.disk.gpt.roles[2].sectors512*512,
        profile.disk.identity.logical,why,sizeof(why));if (backup<0) goto done;
    stage=stage_directory(why,sizeof(why));if (stage<0) goto done;
    if (multios_backup_installation_get_worker(installation,&worker,why,sizeof(why)) ||
        multios_backup_publish_cold(worker.profile_fd,physical,metadata,backup,worker.tool_fd,stage,&worker,
            120000,why,sizeof(why)) || multios_backup_installation_recheck(installation,why,sizeof(why))) goto done;
    rc=0;
done:
    fprintf(stderr,"%s; no_restore_or_ready_grant\n",why);
    if (stage>=0) close(stage);
    if (backup>=0) close(backup);
    if (metadata>=0) close(metadata);
    if (physical>=0) close(physical);
    if (blocks>=0) close(blocks);
    multios_backup_installation_close(installation);return rc;
}
