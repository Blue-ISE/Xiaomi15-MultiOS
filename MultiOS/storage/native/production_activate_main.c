/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Real existing-pool recovery caller. Installs nothing, initializes no IDs,
 * removes no DM objects and grants no Android mount/ready authority. Project
 * maintenance exclusion spans stable UFS FDs, cold tools, mapping and holders.
 * Privileged out-of-protocol writers remain outside this cooperation model. */
#define _GNU_SOURCE
#include "production_activation.h"
#include "backup_revoke.h"
#include "production_source.h"
#ifdef MULTIOS_PRODUCTION_VENDOR
#include "shared_boot.h"
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/fs.h>
#include <linux/magic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <unistd.h>

static int fail(char *why,size_t n,const char *message) { snprintf(why,n,"%s",message);return -1; }
static int root_directory(int fd,unsigned long magic) {
    struct stat st;struct statfs fs;
    /* Read-only installed vendor directories retain their stock root:shell
     * ownership. Live tmpfs/mapper directories still require root:root. */
    return fd<0 || fstat(fd,&st) || !S_ISDIR(st.st_mode) || st.st_uid ||
        (st.st_gid && (magic || st.st_gid!=2000)) || (st.st_mode&0022) ||
        (magic && (fstatfs(fd,&fs) || (unsigned long)fs.f_type!=magic)) ? -1 : 0;
}
static int child_directory(int parent,const char *name,unsigned long magic) {
    int fd=openat(parent,name,O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);
    if (root_directory(fd,magic)) { if (fd>=0) close(fd);return -1; }return fd;
}
static int fixed_file(const char *subdir,const char *name) {
    int system=open(MULTIOS_PRODUCTION_ROOT,O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);
    if (root_directory(system,0)) { if (system>=0) close(system);return -1; }
    int parent=child_directory(system,subdir,0);close(system);if (parent<0) return -1;
    if (!strcmp(subdir,"etc")) { int child=child_directory(parent,"multios",0);close(parent);parent=child;if (parent<0) return -1; }
    int fd=openat(parent,name,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);close(parent);return fd;
}
typedef int (*multios_production_finalize)(void *,const struct multios_disk_report *,
    const struct multios_existing_result *,char *,size_t);
/* Compile-time consumer callback only; not a CLI/profile authorization input. */
static int multios_production_run(int argc,char **argv,multios_production_finalize finalize,void *context) {
    (void)argv;if (argc!=1) { fputs("usage: " MULTIOS_PRODUCTION_COMMAND " (fixed existing-A profile only)\n",stderr);return 2; }
    umask(0077);char why[512]="production caller context unavailable";int rc=1,completion_entered=0;
    int profile=-1,tool=-1,maintenance=-1,blocks=-1,disk=-1,dm=-1,mapper=-1,roles[3]={-1,-1,-1};
    struct multios_production_profile p;struct multios_disk_report report,last;
    struct multios_production_cold cold;struct multios_existing_result result={0};struct multios_txn *txn=NULL;
    if (getuid() || geteuid()) { fail(why,sizeof(why),"root product caller required");goto done; }
    profile=fixed_file("etc",MULTIOS_PRODUCTION_PROFILE_NAME);
    if (profile<0 || multios_production_profile_read(profile,&p,why,sizeof(why))) {
        if (profile<0) fail(why,sizeof(why),"fixed trusted " MULTIOS_PRODUCTION_PROFILE " unavailable");
        goto done;
    }
    if (multios_production_kernel_capacity(why,sizeof(why))) goto done;
    tool=fixed_file("bin","multios-pdata-tools");struct stat tool_stat;
    if (tool<0 || fstat(tool,&tool_stat) || !S_ISREG(tool_stat.st_mode) || tool_stat.st_uid || tool_stat.st_gid ||
        (tool_stat.st_mode&0022) || !(tool_stat.st_mode&0111)) { fail(why,sizeof(why),"fixed root-owned upstream cold tool unavailable");goto done; }
    maintenance=multios_production_maintenance(why,sizeof(why));if (maintenance<0) goto done;
    blocks=multios_production_open_blocks(why,sizeof(why));if (blocks<0) goto done;
    disk=multios_production_open_boot_disk(blocks,&p,&report,why,sizeof(why));if (disk<0) goto done;
    unsigned role_count=multios_gpt_role_count(&p.disk.gpt);
    if (!role_count || (role_count==2 && report.role_devs[2])) {
        fail(why,sizeof(why),"explicit role contract differs from observed roles");goto done;
    }
    for (unsigned i=0;i<role_count;i++) {
        roles[i]=multios_production_open_role(blocks,report.role_devs[i],p.disk.gpt.roles[i].sectors512*512,p.disk.identity.logical,why,sizeof(why));
        if (roles[i]<0) goto done;
    }
    if (multios_production_cold_check(tool,roles[0],&p,&cold,why,sizeof(why)) ||
        multios_disk_read_boot(disk,&p.disk,&last,why,sizeof(why))) goto done;
    if (memcmp(&report,&last,sizeof(report))) { fail(why,sizeof(why),"stable UFS report changed across cold tools");goto done; }
    /* The fixed empty seed and allowed ordinary single-A kernel path retain
     * zero snapshot time and transaction ID. Visible history outside that
     * subset must stop before journal/DM; zero is not provenance authentication.
     * The full XML already bounds all per-device/mapping times by this time. */
    if (cold.time || cold.transaction) {
        fail(why,sizeof(why),"cold metadata history outside trusted initial single-A capacity subset");goto done;
    }
#ifdef MULTIOS_PRODUCTION_FIRST_INSTALL
    /* Separate fixed vendor executable; never a CLI/profile switch. A first
     * mount must not reach the stock formattable fstab over existing mappings.
     * Keep the same maintenance lock and real cold metadata FD through DM. */
    uint64_t mapped=p.thin.id_b ? cold.selected_mapped_blocks : cold.mapped_blocks;
    uint64_t records=p.thin.id_b ? cold.selected_mapping_records : cold.mapping_records;
    if (mapped || records) {
        fail(why,sizeof(why),"first-install requires empty Thin A; preserve existing mappings");goto done;
    }
#endif
    /* Backup can transiently replay its own ext4 journal and revoke its seal.
     * No Thin writable action may precede successful ordinary unmount and the
     * original full cold audit. Keep every cooperating maintenance/role FD. */
    if ((role_count==3 && multios_backup_revoke(roles[2],&p,&report,why,sizeof(why))) ||
        multios_disk_read_boot(disk,&p.disk,&last,why,sizeof(why))) goto done;
    if (memcmp(&report,&last,sizeof(report))) { fail(why,sizeof(why),"stable UFS report changed after Backup revocation");goto done; }
    /* Journal refuses every reopen/retry; mapping failures retain all objects. */
    if (multios_txn_acquire(&p.transaction,&txn,why,sizeof(why))) goto done;
    dm=open("/dev/device-mapper",O_RDWR|O_CLOEXEC|O_NOFOLLOW);struct stat dm_stat;
    if (dm<0 || fstat(dm,&dm_stat) || !S_ISCHR(dm_stat.st_mode) || major(dm_stat.st_rdev)!=10 || minor(dm_stat.st_rdev)!=236) {
        fail(why,sizeof(why),"pinned real writable device-mapper control required");goto done;
    }
    if (multios_existing_activate(dm,txn,&p.thin,&p.disk,&report,&result,why,sizeof(why)) ||
        multios_production_holders(&report,&result,why,sizeof(why))) goto done;
    if (mkdirat(blocks,"mapper",0755) && errno!=EEXIST) { fail(why,sizeof(why),"fixed mapper directory unavailable; preserve mappings");goto done; }
    mapper=child_directory(blocks,"mapper",TMPFS_MAGIC);
    if (mapper<0 || multios_production_publish_at(mapper,result.objects[1].dev,why,sizeof(why))) goto done;
    if (multios_production_holders(&report,&result,why,sizeof(why))) goto done;
#ifdef MULTIOS_PRODUCTION_VENDOR
    /* Full cold XML already proved exact IDs and disjoint physical extents.
     * Publish the immutable cold peer accounting before Android can mount.
     * All original role/maintenance/DM descriptors remain held here. Failure
     * preserves the receipt/objects and must never release ready authority. */
    if (p.thin.id_b && multios_shared_boot_publish(&p,&cold,&report,&result,why,sizeof(why))) goto done;
#endif
    /* All maintenance, role, tool and DM FDs remain held through completion.
     * A failed completion preserves the objects just like activation failure. */
    if (finalize) {
        completion_entered=1;
        if (finalize(context,&report,&result,why,sizeof(why))) goto done;
    }
    printf("mappings_verified=1 startup_ready=%u node=%s pool=%u:%u a=%u:%u cold_transaction=%llu\n",finalize ? 1u : 0u,MULTIOS_PRODUCTION_NODE,
        major((dev_t)result.objects[0].dev),minor((dev_t)result.objects[0].dev),major((dev_t)result.objects[1].dev),minor((dev_t)result.objects[1].dev),
        (unsigned long long)cold.transaction);rc=0;
done:
    if (rc) fprintf(stderr,"multios-thin-activate failed startup_ready=%s: %s; preserve pool=%llu a=%llu step=%u\n",
        completion_entered ? "unconfirmed" : "0",why,
        (unsigned long long)result.objects[0].dev,(unsigned long long)result.objects[1].dev,result.last_step);
    if (mapper>=0) close(mapper);
    if (dm>=0) close(dm);
    multios_txn_close(txn);
    for (unsigned i=0;i<3;i++) if (roles[i]>=0) close(roles[i]);
    if (disk>=0) close(disk);
    if (blocks>=0) close(blocks);
    if (maintenance>=0) close(maintenance);
    if (tool>=0) close(tool);
    if (profile>=0) close(profile);
    return rc;
}
int main(int argc,char **argv) { return multios_production_run(argc,argv,NULL,NULL); }
