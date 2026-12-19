/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Query-only UFS reader. No activation, block mutation, or automatic repair. */
#define _GNU_SOURCE
#include "disk_identity.h"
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
#include <sys/utsname.h>
#include <unistd.h>

static int refuse(char *why,size_t size,const char *message) {
    if (why && size) snprintf(why,size,"%s",message);
    return -1;
}
static int path_join(char out[PATH_MAX],const char *root,const char *leaf) {
    int n=snprintf(out,PATH_MAX,"%s/%s",root,leaf);return n<0 || n>=PATH_MAX ? -1 : 0;
}
static int text(const char *path,char *out,size_t size,unsigned long magic) {
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);struct statfs fs;
    if (fd<0) return -1;
    if (fstatfs(fd,&fs) || (unsigned long)fs.f_type!=magic) { close(fd);return -1; }
    size_t used=0;
    for (;;) {
        ssize_t n=read(fd,out+used,size-1-used);
        if (n<0 && errno==EINTR) continue;
        if (n<0) { close(fd);return -1; }
        if (!n) break;
        used+=(size_t)n;
        if (used==size-1) { close(fd);return -1; }
    }
    close(fd);out[used]=0;return memchr(out,0,used) ? -1 : 0;
}
static int number(const char *path,uint64_t *out) {
    char value[64];
    if (text(path,value,sizeof(value),SYSFS_MAGIC) || value[0]<'0' || value[0]>'9') return -1;
    char *end;errno=0;unsigned long long n=strtoull(value,&end,10);
    if (errno || (*end && strcmp(end,"\n"))) return -1;
    *out=n;return 0;
}
static int block_query(int fd,unsigned long request,void *out) {
    if (request!=BLKGETSIZE64 && request!=BLKSSZGET && request!=BLKROGET) { errno=EINVAL;return -1; }
    return ioctl(fd,request,out);
}
static int qcom_ancestor(const char *root) {
    char current[PATH_MAX],path[PATH_MAX],resolved[PATH_MAX];snprintf(current,sizeof(current),"%s",root);
    for (unsigned i=0;i<64;i++) {
        if (path_join(path,current,"driver")) return -1;
        if (realpath(path,resolved)) {
            if (!strcmp(resolved,"/sys/bus/platform/drivers/ufshcd-qcom")) return 0;
        } else if (errno!=ENOENT && errno!=ENOTDIR) return -1;
        char *slash=strrchr(current,'/');if (!slash || slash==current || !strcmp(current,"/sys/devices")) break;*slash=0;
    }
    return -1;
}
static int lun_number(const char *device,uint64_t *lun) {
    const char *name=strrchr(device,'/');if (!name) return -1;name++;
    for (unsigned field=0;field<4;field++) {
        if (*name<'0' || *name>'9') return -1;
        errno=0;char *end;unsigned long long value=strtoull(name,&end,10);
        if (errno || (field<3 && (*end!=':' || value>UINT32_MAX)) || (field==3 && *end)) return -1;
        if (field==3) *lun=value;
        name=end+1;
    }
    return 0;
}
static int ram_identity(struct multios_disk_identity *id) {
#ifdef MULTIOS_DISK_RAM_FIXTURE
    struct utsname u;char cmdline[4096];
    if (getuid() || geteuid() || uname(&u) || strcmp(u.machine,"aarch64") ||
        text("/proc/cmdline",cmdline,sizeof(cmdline),PROC_SUPER_MAGIC) || !strstr(cmdline," multios_topology_lab=1 ") ||
        id->dev!=(uint64_t)makedev(7,4) || id->bytes!=268435456 || id->logical!=4096) return -1;
    /* P20's collector must independently verify exact /lab tmpfs backing before
     * any GPT reads; its opaque flag is checked in capture(). */
    strcpy(id->wwid,"ram-fixture-not-ufs");id->lun=0;return 0;
#else
    (void)id;return -1;
#endif
}
static int identity(int fd,uint32_t provider,struct multios_disk_identity *id,char *why,size_t size) {
    memset(id,0,sizeof(*id));struct stat st;int logical=0,ro=0;
    if (fstat(fd,&st) || !S_ISBLK(st.st_mode) || block_query(fd,BLKGETSIZE64,&id->bytes) ||
        block_query(fd,BLKSSZGET,&logical) || block_query(fd,BLKROGET,&ro) || ro<0 || ro>1 ||
        (logical!=512 && logical!=4096) || !id->bytes || id->bytes>INT64_MAX || id->bytes%(unsigned)logical)
        return refuse(why,size,"block fd geometry unavailable");
    id->dev=(uint64_t)st.st_rdev;id->logical=(uint32_t)logical;id->provider=provider;
    char link[128],root[PATH_MAX],path[PATH_MAX],value[64],extra;unsigned ma,mi;
    snprintf(link,sizeof(link),"/sys/dev/block/%u:%u",major(st.st_rdev),minor(st.st_rdev));
    if (!realpath(link,root) || strncmp(root,"/sys/devices/",13) || path_join(path,root,"partition"))
        return refuse(why,size,"physical sysfs root unavailable");
    if (!lstat(path,&st) || errno!=ENOENT) return refuse(why,size,"whole-disk fd required");
    uint64_t sectors=0,syslogical=0,sysro=0;
    if (path_join(path,root,"dev") || text(path,value,sizeof(value),SYSFS_MAGIC) || sscanf(value,"%u:%u %c",&ma,&mi,&extra)!=2 ||
        (uint64_t)makedev(ma,mi)!=id->dev || path_join(path,root,"size") || number(path,&sectors) || sectors!=id->bytes/512 ||
        path_join(path,root,"queue/logical_block_size") || number(path,&syslogical) || syslogical!=id->logical ||
        path_join(path,root,"ro") || number(path,&sysro) || sysro!=(unsigned)ro)
        return refuse(why,size,"fd/sysfs disk geometry disagree");
    if (provider==MULTIOS_DISK_RAM) {
        if (ram_identity(id)) return refuse(why,size,"RAM provider unavailable in this build/context");
        return 0;
    }
    if (provider!=MULTIOS_DISK_UFS || qcom_ancestor(root)) return refuse(why,size,"Qcom UFS ancestor unavailable");
    char device[PATH_MAX],subsystem[PATH_MAX];
    if (path_join(path,root,"device") || !realpath(path,device) || strncmp(device,"/sys/devices/",13) ||
        path_join(path,device,"subsystem") || !realpath(path,subsystem) || strcmp(subsystem,"/sys/bus/scsi") ||
        lun_number(device,&id->lun) || path_join(path,device,"type") || number(path,&syslogical) || syslogical ||
        path_join(path,device,"wwid") || text(path,id->wwid,sizeof(id->wwid),SYSFS_MAGIC))
        return refuse(why,size,"SCSI UFS WWID/LUN unavailable");
    size_t n=strlen(id->wwid);if (n && id->wwid[n-1]=='\n') id->wwid[--n]=0;
    if (!n) return refuse(why,size,"SCSI UFS WWID empty");
    return 0;
}
static uint32_t le32(const unsigned char *p) { return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24; }
static uint64_t le64(const unsigned char *p) { return le32(p)|(uint64_t)le32(p+4)<<32; }
struct raw_gpt { unsigned char blocks[3][4096],tables[2][32768];size_t table_bytes[2]; };
struct observation {
    struct multios_disk_identity identity;
    struct raw_gpt raw;
    struct multios_block_snapshot blocks;
    struct multios_gpt_layout gpt;
    struct multios_disk_report report;
};
static int read_all(int fd,void *buffer,size_t count,uint64_t offset,unsigned sector) {
    size_t used=0,rounded=(count+sector-1)/sector*sector;
    if (count>32768 || offset%sector || offset>INT64_MAX || rounded>(uint64_t)INT64_MAX-offset) return -1;
    void *aligned=NULL;
    if (posix_memalign(&aligned,4096,rounded)) return -1;
    unsigned char *p=aligned;int rc=-1;
    while (used<rounded) {
        ssize_t n=pread(fd,p+used,rounded-used,(off_t)(offset+used));
        if (n<0 && errno==EINTR) continue;
        if (n<=0 || (size_t)n%sector) goto done;
        used+=(size_t)n;
    }
    memcpy(buffer,aligned,count);rc=0;
done:free(aligned);return rc;
}
static int gpt_read(int fd,const struct multios_disk_identity *id,struct raw_gpt *raw,struct multios_gpt_layout *out,char *why,size_t size,int runtime) {
    uint32_t sector=id->logical;
    if (id->bytes/sector<6 || read_all(fd,raw->blocks[0],sector,0,sector) || read_all(fd,raw->blocks[1],sector,sector,sector) ||
        read_all(fd,raw->blocks[2],sector,id->bytes-sector,sector)) return refuse(why,size,"GPT header read failed");
    for (unsigned i=0;i<2;i++) {
        const unsigned char *h=raw->blocks[i+1];uint32_t count=le32(h+80),width=le32(h+84);uint64_t lba=le64(h+72);
        if (memcmp(h,"EFI PART",8) || !count || count>MULTIOS_GPT_MAX || width!=128 || lba<2 || lba>=id->bytes/sector ||
            ((uint64_t)count*128+sector-1)/sector*sector>id->bytes-lba*sector) return refuse(why,size,"bounded GPT table extent required");
        raw->table_bytes[i]=(size_t)count*128;
        if (read_all(fd,raw->tables[i],raw->table_bytes[i],lba*sector,sector)) return refuse(why,size,"GPT table read failed");
    }
    struct multios_gpt_view v={.disk_bytes=id->bytes,.logical_bytes=sector,.mbr=raw->blocks[0],.primary=raw->blocks[1],.backup=raw->blocks[2],
        .primary_entries=raw->tables[0],.backup_entries=raw->tables[1],.mbr_bytes=sector,.primary_bytes=sector,.backup_bytes=sector,
        .primary_entry_bytes=raw->table_bytes[0],.backup_entry_bytes=raw->table_bytes[1]};
    return runtime ? multios_gpt_validate_runtime(&v,out,why,size) : multios_gpt_validate(&v,out,why,size);
}
static int capture(int fd,const struct multios_disk_expect *e,struct observation *o,char *why,size_t size,int runtime) {
    if (identity(fd,e->identity.provider,&o->identity,why,size) || multios_block_collect(&o->blocks,why,size)) return -1;
    unsigned root=0;
    for (size_t i=0;i<o->blocks.count;i++) if (o->blocks.nodes[i].dev==o->identity.dev) {
        if (o->blocks.nodes[i].kind!=MULTIOS_BLOCK_DISK || o->blocks.nodes[i].opaque_backing)
            return refuse(why,size,"physical backing is not modelled");
        root++;
    }
    if (root!=1) return refuse(why,size,"physical backing is missing/ambiguous");
    if (gpt_read(fd,&o->identity,&o->raw,&o->gpt,why,size,runtime)) return -1;
    return multios_disk_match(&o->identity,&o->gpt,&o->blocks,e,&o->report,why,size);
}
static int disk_read(int source,const struct multios_disk_expect *e,struct multios_disk_report *out,char *why,size_t size,int stable) {
    if (out) memset(out,0,sizeof(*out));
    if (!e || !out || !why || !size) return refuse(why,size,"read-only fd expectation/output required");
    int fd=fcntl(source,F_DUPFD_CLOEXEC,3);
    if (fd<0) return refuse(why,size,"source fd unavailable");
    int flags=fcntl(fd,F_GETFL);struct stat st;
    if (flags<0 || (flags&O_ACCMODE)!=O_RDONLY || (flags&O_PATH) || fstat(fd,&st) || !S_ISBLK(st.st_mode)) {
        close(fd);return refuse(why,size,"read-only non-O_PATH block fd required");
    }
    if (!(flags&O_DIRECT)) { close(fd);return refuse(why,size,"O_DIRECT block fd required"); }
    struct multios_disk_expect bound;
    if (stable) {
        struct multios_disk_identity current;
        if (e->identity.provider!=MULTIOS_DISK_UFS || e->identity.dev ||
            identity(fd,MULTIOS_DISK_UFS,&current,why,size) ||
            multios_disk_bind_current(e,&current,&bound,why,size)) {
            close(fd);return refuse(why,size,"stable UFS fd identity binding failed");
        }
        e=&bound;
    }
    struct observation *first=calloc(1,sizeof(*first)),*second=calloc(1,sizeof(*second));int rc=-1;
    if (!first || !second) refuse(why,size,"bounded observation allocation failed");
    else if (!capture(fd,e,first,why,size,stable==2) && !capture(fd,e,second,why,size,stable==2)) {
        struct multios_disk_identity last;
        if (identity(fd,e->identity.provider,&last,why,size)) rc=-1;
        else if (memcmp(first,second,sizeof(*first)) || memcmp(&last,&second->identity,sizeof(last)))
            refuse(why,size,"disk/GPT/kernel observation changed");
        else { *out=second->report;snprintf(why,size,"two matching readonly observations; not a write grant");rc=0; }
    }
    free(first);free(second);close(fd);return rc;
}
int multios_disk_read(int source,const struct multios_disk_expect *e,struct multios_disk_report *out,char *why,size_t size) {
    return disk_read(source,e,out,why,size,0);
}
int multios_disk_read_stable(int source,const struct multios_disk_expect *e,struct multios_disk_report *out,char *why,size_t size) {
    return disk_read(source,e,out,why,size,1);
}
int multios_disk_read_boot(int source,const struct multios_disk_expect *e,struct multios_disk_report *out,char *why,size_t size) {
    return disk_read(source,e,out,why,size,2);
}
