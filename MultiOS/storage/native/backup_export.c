/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Physical cold metadata -> ordinary RAM export. Reuses the production UFS,
 * maintenance and real upstream cold checker; version publication stays in
 * thin_metadata_backup rather than adding a second format/publisher. */
#define _GNU_SOURCE
#include "backup_export.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/magic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define EXPORT_CHUNK (1024u*1024u)
#define EXPORT_LIMIT (UINT64_C(16)*1024*1024*1024)
/* This is a minimum local policy headroom, not a memory reservation or proof
 * that concurrent allocations/reclaim/cgroup limits cannot cause OOM. */
#define EXPORT_RAM_RESERVE (UINT64_C(256)*1024*1024)
static int export_fail(char *why,size_t n,const char *message) {
    if (why && n) snprintf(why,n,"%s",message);
    return -1;
}
static int readonly_fd(int fd) {
    int flags=fcntl(fd,F_GETFL);
    return flags<0 || (flags&O_ACCMODE)!=O_RDONLY || (flags&O_PATH) ? -1 : 0;
}
static int staging_directory(int fd) {
    struct stat st;struct statfs fs;
    return fstat(fd,&st) || fstatfs(fd,&fs) || !S_ISDIR(st.st_mode) || st.st_uid!=geteuid() ||
        (st.st_mode&07777)!=0700 || (unsigned long)fs.f_type!=TMPFS_MAGIC ? -1 : 0;
}
static int available_from_meminfo(const char *body,size_t count,uint64_t *out) {
    if (!body || !out || !count || count>65536 || memchr(body,0,count)) return -1;
    unsigned found=0;uint64_t available=0;
    for (size_t offset=0;offset<count;) {
        const char *line=body+offset,*end=memchr(line,'\n',count-offset);
        if (!end) return -1;
        size_t length=(size_t)(end-line);offset+=length+1;
        if (length<13 || memcmp(line,"MemAvailable:",13)) continue;
        if (found++) return -1;
        const char *p=line+13;
        while (p<end && (*p==' ' || *p=='\t')) p++;
        if (p==end || *p<'0' || *p>'9') return -1;
        uint64_t number=0;
        while (p<end && *p>='0' && *p<='9') {
            unsigned digit=(unsigned)(*p++-'0');
            if (number>(UINT64_MAX-digit)/10) return -1;
            number=number*10+digit;
        }
        if (p==end || (*p!=' ' && *p!='\t')) return -1;
        while (p<end && (*p==' ' || *p=='\t')) p++;
        if (end-p<2 || memcmp(p,"kB",2)) return -1;
        p+=2;while (p<end && (*p==' ' || *p=='\t')) p++;
        if (p!=end || number>UINT64_MAX/1024) return -1;
        available=number*1024;
    }
    if (found!=1) return -1;
    *out=available;return 0;
}
static int memory_available(uint64_t *out) {
    int fd=open("/proc/meminfo",O_RDONLY|O_CLOEXEC|O_NOFOLLOW);struct statfs fs;
    if (fd<0) return -1;
    if (fstatfs(fd,&fs) || (unsigned long)fs.f_type!=PROC_SUPER_MAGIC) { close(fd);return -1; }
    char body[65536];size_t used=0;int rc=-1;
    for (;;) {
        if (used==sizeof(body)) break;
        ssize_t got=read(fd,body+used,sizeof(body)-used);
        if (got<0 && errno==EINTR) continue;
        if (got<0) break;
        if (!got) { rc=available_from_meminfo(body,used,out);break; }
        used+=(size_t)got;
    }
    close(fd);return rc;
}
static int export_capacity_budget(uint64_t bytes,uint64_t filesystem,uint64_t memory) {
    uint64_t overhead=2*EXPORT_CHUNK+EXPORT_RAM_RESERVE;
    if (bytes>UINT64_MAX-overhead) return -1;
    uint64_t required=bytes+overhead;
    return filesystem<required || memory<required ? -1 : 0;
}
static int export_capacity_check(int parent,uint64_t bytes,char *why,size_t n) {
    struct statvfs fs;uint64_t memory=0;
    if (fstatvfs(parent,&fs) || !fs.f_frsize || fs.f_bavail>UINT64_MAX/fs.f_frsize ||
        !fs.f_favail || memory_available(&memory))
        return export_fail(why,n,"RAM staging capacity query unavailable; no export created");
    if (export_capacity_budget(bytes,(uint64_t)fs.f_bavail*fs.f_frsize,memory))
        return export_fail(why,n,"RAM staging capacity insufficient: metadata + 2MiB buffers + 256MiB reserve");
    return 0;
}
static int read_exact(int fd,void *buffer,size_t bytes,uint64_t offset,uint32_t alignment) {
    size_t used=0;
    while (used<bytes) {
        ssize_t got=pread(fd,(char *)buffer+used,bytes-used,(off_t)(offset+used));
        if (got<0 && errno==EINTR) continue;
        if (got<=0 || (size_t)got>bytes-used || (alignment && (size_t)got%alignment)) return -1;
        used+=(size_t)got;
    }
    return 0;
}
static int write_exact(int fd,const void *buffer,size_t bytes,uint64_t offset) {
    size_t used=0;
    while (used<bytes) {
        ssize_t got=pwrite(fd,(const char *)buffer+used,bytes-used,(off_t)(offset+used));
        if (got<0 && errno==EINTR) continue;
        if (got<=0 || (size_t)got>bytes-used) return -1;
        used+=(size_t)got;
    }
    return 0;
}
static int compare_export(int source,int output,uint64_t bytes,uint32_t alignment,void *a,void *b) {
    for (uint64_t offset=0;offset<bytes;) {
        size_t count=bytes-offset>EXPORT_CHUNK ? EXPORT_CHUNK : (size_t)(bytes-offset);
        if (read_exact(source,a,count,offset,alignment) || read_exact(output,b,count,offset,0) || memcmp(a,b,count)) return -1;
        offset+=count;
    }
    return 0;
}
/* The physical entry owns provenance. This private copy boundary also accepts
 * readonly ordinary exports so its actual filesystem I/O is host-testable. */
static int copy_export_at(int source,uint64_t bytes,uint32_t logical,int parent,int *out,char *why,size_t n) {
    if (out) *out=-1;
    if (!out || readonly_fd(source) || staging_directory(parent) ||
        logical!=4096 || bytes<UINT64_C(4)*1024*1024 || bytes>EXPORT_LIMIT || bytes%logical)
        return export_fail(why,n,"readonly source, bounded aligned metadata and private tmpfs staging required");
    if (export_capacity_check(parent,bytes,why,n)) return -1;
    int target=-1,check=-1,rc=-1;void *a=NULL,*b=NULL;
    if (posix_memalign(&a,4096,EXPORT_CHUNK) || posix_memalign(&b,4096,EXPORT_CHUNK)) {
        export_fail(why,n,"bounded aligned export buffers unavailable");goto done;
    }
    target=openat(parent,MULTIOS_BACKUP_EXPORT_NAME,O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if (target<0) { export_fail(why,n,"new metadata export name unavailable; preserve existing evidence");goto done; }
    for (uint64_t offset=0;offset<bytes;) {
        size_t count=bytes-offset>EXPORT_CHUNK ? EXPORT_CHUNK : (size_t)(bytes-offset);
        if (read_exact(source,a,count,offset,logical) || write_exact(target,a,count,offset)) {
            export_fail(why,n,"metadata export incomplete; preserve pending evidence");goto done;
        }
        offset+=count;
    }
    if (fsync(target) || fchmod(target,0444) || fsync(target)) {
        export_fail(why,n,"metadata export sync failed; preserve pending evidence");goto done;
    }
    check=openat(parent,MULTIOS_BACKUP_EXPORT_NAME,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    struct stat original,readback,entry;
    if (check<0 || fstat(target,&original) || fstat(check,&readback) ||
        fstatat(parent,MULTIOS_BACKUP_EXPORT_NAME,&entry,AT_SYMLINK_NOFOLLOW) ||
        !S_ISREG(readback.st_mode) || readback.st_nlink!=1 || readback.st_uid!=geteuid() ||
        (readback.st_mode&07777)!=0444 || (uint64_t)readback.st_size!=bytes ||
        original.st_dev!=readback.st_dev || original.st_ino!=readback.st_ino ||
        readback.st_dev!=entry.st_dev || readback.st_ino!=entry.st_ino ||
        compare_export(source,check,bytes,logical,a,b)) {
        export_fail(why,n,"independent metadata export readback differs; preserve pending evidence");goto done;
    }
    if (fsync(parent)) { export_fail(why,n,"export naming durability uncertain; preserve pending evidence");goto done; }
    *out=check;check=-1;rc=0;
done:
    if (check>=0) close(check);
    if (target>=0) close(target);
    free(a);free(b);return rc;
}
void multios_backup_export_close(struct multios_backup_export *out) {
    if (!out) return;
    if (out->metadata_fd>=0) close(out->metadata_fd);
    if (out->maintenance_fd>=0) close(out->maintenance_fd);
    memset(out,0,sizeof(*out));out->metadata_fd=out->maintenance_fd=-1;
}
int multios_backup_export_begin(int disk,int metadata,int tool,const struct multios_production_profile *p,
    int staging,struct multios_backup_export *out,char *why,size_t n) {
    if (out) { memset(out,0,sizeof(*out));out->metadata_fd=out->maintenance_fd=-1; }
    if (!p || !out || !why || !n || getuid() || geteuid() || disk<3 || metadata<3 || tool<3 ||
        disk==metadata || disk==tool || metadata==tool || readonly_fd(disk) || readonly_fd(metadata) ||
        staging_directory(staging) || p->disk.identity.provider!=MULTIOS_DISK_UFS || p->disk.identity.dev)
        return export_fail(why,n,"trusted cold UFS profile, distinct readonly FDs and private RAM staging required");
    struct stat st;uint64_t bytes=0;int logical=0,flags=fcntl(metadata,F_GETFL);
    if (fstat(metadata,&st) || !S_ISBLK(st.st_mode) || !(flags&O_DIRECT) ||
        ioctl(metadata,BLKGETSIZE64,&bytes) || ioctl(metadata,BLKSSZGET,&logical) ||
        logical!=4096 || bytes!=p->thin.metadata_bytes || bytes<UINT64_C(4)*1024*1024 || bytes>EXPORT_LIMIT)
        return export_fail(why,n,"exact readonly DIRECT physical metadata block FD required");
    if (export_capacity_check(staging,bytes,why,n)) return -1;
    int source=fcntl(metadata,F_DUPFD_CLOEXEC,10),physical=fcntl(disk,F_DUPFD_CLOEXEC,10),exported=-1;
    if (source<0 || physical<0) {
        if (source>=0) close(source);
        if (physical>=0) close(physical);
        return export_fail(why,n,"physical export FD duplication failed");
    }
    int rc=-1;struct multios_disk_report before,after;struct multios_production_cold cold,copy;
    out->maintenance_fd=multios_production_maintenance(why,n);if (out->maintenance_fd<0) goto done;
    if (multios_disk_read_stable(physical,&p->disk,&before,why,n) || before.role_devs[0]!=(uint64_t)st.st_rdev ||
        multios_production_cold_check(tool,source,p,&cold,why,n)) goto done;
    if (copy_export_at(source,bytes,(uint32_t)logical,staging,&exported,why,n) ||
        multios_production_cold_check(tool,exported,p,&copy,why,n) || memcmp(&cold,&copy,sizeof(cold)) ||
        multios_disk_read_stable(physical,&p->disk,&after,why,n) || memcmp(&before,&after,sizeof(before))) {
        export_fail(why,n,"physical export/cold UFS state differs; preserve pending evidence");goto done;
    }
    out->metadata_fd=exported;exported=-1;out->bytes=bytes;out->disk=before;out->cold=cold;
    snprintf(why,n,"cold physical metadata exported and read back; keep maintenance context; publication/data generation unproven");rc=0;
done:
    close(source);close(physical);
    if (exported>=0) close(exported);
    if (rc) multios_backup_export_close(out);
    return rc;
}
