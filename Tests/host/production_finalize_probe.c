/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Actual shared caller with hardware/syscall boundaries substituted. All FD
 * handles are real dup FDs; callback verifies none was closed before entry. */
#define _GNU_SOURCE
#define open probe_open
#define openat probe_openat
#define fstat probe_fstat
#define fstatfs probe_fstatfs
#define fdopendir probe_fdopendir
#define readdir probe_readdir
#define closedir probe_closedir
#define realpath probe_realpath
#define ioctl probe_ioctl
#define mkdirat probe_mkdirat
#define main recovery_main
#include "production_activate_main.c"
#include "production_source.c"
#undef main
#undef open
#undef openat
#undef fstat
#undef fstatfs
#undef fdopendir
#undef readdir
#undef closedir
#undef realpath
#undef ioctl
#undef mkdirat
#include <stdarg.h>
#include "shared_boot.h"

enum { DIRECTORY=1, PROFILE, TOOL, MAINTENANCE, SYS, DISK, ROLE, DM, MAPPER, INSTALLED };
#ifdef PROBE_SLOT_B
#define PROBE_PROFILE "thin-b.profile"
#else
#define PROBE_PROFILE "thin-a.profile"
#endif
static int kinds[1024],opened,cleanup_started,finalized,holder_calls,capacity_checked,hardware_started,transaction_started,dm_opened,backup_revoked,receipt_published;
static const char *mode;
static int handle(int kind) { int fd=dup(2);if (fd<0 || fd>=1024) exit(90);kinds[fd]=kind;opened++;return fd; }
int probe_open(const char *path,int flags,...) {
    (void)flags;
    if (!strcmp(path,"/sys/class/block")) return handle(SYS);
    if (!strcmp(path,"/dev/device-mapper")) { dm_opened++;return handle(DM); }
    if (!strcmp(path,MULTIOS_PRODUCTION_ROOT)) return handle(INSTALLED);
    return handle(DIRECTORY);
}
int probe_openat(int parent,const char *path,int flags,...) {
    (void)parent;(void)flags;
    return handle(!strcmp(path,PROBE_PROFILE) ? PROFILE : !strcmp(path,"multios-pdata-tools") ? TOOL :
        !strcmp(path,"sda") ? DISK : !strcmp(path,"sda1") ? ROLE : !strcmp(path,"mapper") ? MAPPER : kinds[parent]==INSTALLED ? INSTALLED : DIRECTORY);
}
int probe_fstat(int fd,struct stat *st) {
    memset(st,0,sizeof(*st));st->st_mode=S_IFDIR|0755;
    if (kinds[fd]==INSTALLED && !strncmp(mode,"stock-owner",11)) {
        st->st_gid=2000;
        if (!strcmp(mode,"stock-owner-writable")) st->st_mode|=0020;
        if (!strcmp(mode,"stock-owner-foreign")) st->st_gid=123;
    }
    if (kinds[fd]==MAPPER && !strcmp(mode,"mapper-shell")) st->st_gid=2000;
    if (kinds[fd]==TOOL) st->st_mode=S_IFREG|0555;
    if (kinds[fd]==DM) { st->st_mode=S_IFCHR|0600;st->st_rdev=makedev(10,236); }
    if (kinds[fd]==ROLE) { st->st_mode=S_IFBLK|0600;st->st_rdev=makedev(8,1); }
    return 0;
}
int probe_fstatfs(int fd,struct statfs *s) { memset(s,0,sizeof(*s));s->f_type=kinds[fd]==SYS ? SYSFS_MAGIC : TMPFS_MAGIC;return 0; }
DIR *probe_fdopendir(int fd) { return (DIR *)(intptr_t)fd; }
struct dirent *probe_readdir(DIR *d) { (void)d;static struct dirent e;static int once;
    if (once++) return NULL;strcpy(e.d_name,"sda");return &e;
}
int probe_closedir(DIR *d) { return close((int)(intptr_t)d); }
char *probe_realpath(const char *path,char *resolved) { (void)path;strcpy(resolved,"/sys/devices/mock/sda1");return resolved; }
int probe_ioctl(int fd,unsigned long request,...) {
    (void)fd;va_list ap;va_start(ap,request);void *p=va_arg(ap,void *);va_end(ap);
    if (request==BLKGETSIZE64) *(uint64_t *)p=4096;
    else if (request==BLKSSZGET) *(int *)p=4096;
    else if (request==BLKROGET) *(int *)p=0;
    else return -1;return 0;
}
int probe_mkdirat(int fd,const char *name,mode_t m) { (void)fd;(void)name;(void)m;return 0; }
int multios_production_profile_read(int fd,struct multios_production_profile *p,char *w,size_t n) {
    if (kinds[fd]!=PROFILE) return fail(w,n,"wrong slot profile opened");
    memset(p,0,sizeof(*p));p->disk.identity.logical=4096;
    int external=!strncmp(mode,"external-",9);
    p->disk.gpt.role_count=external ? 2 : 3;
    if (!strncmp(mode,"peer-",5) || !strncmp(mode,"selected-",9) || !strncmp(mode,"receipt-",8)) p->thin.id_b=1;
    for (unsigned i=0;i<p->disk.gpt.role_count;i++) p->disk.gpt.roles[i].sectors512=8;return 0;
}
int multios_production_kernel_capacity(char *w,size_t n) {
    capacity_checked++;
    return !strcmp(mode,"kernel-fail") ? fail(w,n,"checkpoint kernel unavailable") : 0;
}
int multios_production_maintenance(char *w,size_t n) { (void)w;(void)n;hardware_started++;return handle(MAINTENANCE); }
int multios_disk_read_stable(int fd,const struct multios_disk_expect *p,struct multios_disk_report *r,char *w,size_t n) {
    (void)fd;(void)w;(void)n;memset(r,0,sizeof(*r));
    for (unsigned i=0;i<multios_gpt_role_count(&p->gpt);i++) r->role_devs[i]=makedev(8,1);
    if (!strcmp(mode,"external-extra-role")) r->role_devs[2]=makedev(8,2);
    if (!strcmp(mode,"backup-report-change") && backup_revoked) r->disk_guid[0]=1;return 0;
}
int multios_disk_read_boot(int fd,const struct multios_disk_expect *p,struct multios_disk_report *r,char *w,size_t n) {
    return multios_disk_read_stable(fd,p,r,w,n);
}
int multios_backup_revoke(int backup,const struct multios_production_profile *p,const struct multios_disk_report *r,char *w,size_t n) {
    if (kinds[backup]!=ROLE || !p || !r || transaction_started || dm_opened || finalized) exit(94);
    backup_revoked++;
    return !strcmp(mode,"backup-fail") ? fail(w,n,"Backup revoke/unmount not confirmed") : 0;
}
int multios_production_cold_check(int t,int m,const struct multios_production_profile *p,struct multios_production_cold *c,char *w,size_t n) {
    (void)t;(void)m;(void)p;(void)w;(void)n;memset(c,0,sizeof(*c));
    if (!strcmp(mode,"cold-transaction")) c->transaction=1;
    if (!strcmp(mode,"cold-time")) c->time=1;
    if (strstr(mode,"cold-mapped")) c->mapped_blocks=1;
    if (strstr(mode,"cold-records")) c->mapping_records=1;
    if (!strncmp(mode,"selected-",9)) {
        c->selected_mapped_blocks=c->mapped_blocks;c->selected_mapping_records=c->mapping_records;
    }
    return 0;
}
int multios_txn_acquire(const struct multios_txn_expected *p,struct multios_txn **t,char *w,size_t n) { (void)p;(void)w;(void)n;transaction_started++;*t=(void *)1;return 0; }
void multios_txn_close(struct multios_txn *t) { if (t) cleanup_started=1; }
int multios_existing_activate(int dm,struct multios_txn *t,const struct multios_thin_profile *p,const struct multios_disk_expect *d,const struct multios_disk_report *r,struct multios_existing_result *o,char *w,size_t n) {
    (void)dm;(void)t;(void)p;(void)d;(void)r;memset(o,0,sizeof(*o));o->objects[0].dev=makedev(253,0);o->objects[1].dev=makedev(253,1);
    return strstr(mode,"activate-fail") ? fail(w,n,"activation failure") : 0;
}
int multios_production_holders(const struct multios_disk_report *r,const struct multios_existing_result *o,char *w,size_t n) {
    (void)r;(void)o;holder_calls++;return !strcmp(mode,"holder-fail") && holder_calls==2 ? fail(w,n,"holder failure") : 0;
}
int multios_production_publish_at(int fd,uint64_t d,char *w,size_t n) { (void)fd;(void)d;(void)w;(void)n;return 0; }
int multios_shared_boot_publish(const struct multios_production_profile *p,const struct multios_production_cold *c,
    const struct multios_disk_report *r,const struct multios_existing_result *o,char *w,size_t n) {
    if (!p || !p->thin.id_b || !c || !r || !o || holder_calls!=2 || cleanup_started || finalized) exit(95);
    receipt_published++;
    return !strcmp(mode,"receipt-fail") ? fail(w,n,"receipt publication failure") : 0;
}
static int finalize(void *ctx,const struct multios_disk_report *r,const struct multios_existing_result *o,char *w,size_t n) {
    if (ctx!=(void *)42 || !r || o->objects[1].dev!=makedev(253,1) || holder_calls!=2 || cleanup_started) exit(91);
    int count[11]={0};for (int fd=3;fd<1024;fd++) if (kinds[fd] && fcntl(fd,F_GETFD)>=0) count[kinds[fd]]++;
    if (!count[PROFILE] || !count[TOOL] || !count[MAINTENANCE] || !count[DISK] ||
        count[ROLE]!=(!strncmp(mode,"external-",9) ? 2 : 3) || !count[DM] || !count[MAPPER]) exit(92);
    finalized++;puts("FINALIZE_ALL_FDS_LIVE");
    return !strcmp(mode,"finalize-fail") ? fail(w,n,"finalize failure") : 0;
}
int main(int argc,char **argv) {
    if (argc!=2) return 93;mode=argv[1];char *args[]={"probe",NULL};
    int rc=multios_production_run(1,args,!strcmp(mode,"recovery") ? NULL : finalize,(void *)42);
    int live=0;for (int fd=3;fd<1024;fd++) if (kinds[fd] && fcntl(fd,F_GETFD)>=0) live++;
    printf("rc=%d finalized=%d live=%d cleaned=%d opened=%d capacity_checked=%d hardware_started=%d transaction_started=%d dm_opened=%d backup_revoked=%d receipt_published=%d\n",rc,finalized,live,cleanup_started,opened,capacity_checked,hardware_started,transaction_started,dm_opened,backup_revoked,receipt_published);return rc;
}
