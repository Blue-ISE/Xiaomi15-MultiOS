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
#include "effective_fstab.h"
#include "production_slot.h"
#include "txn_hash.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <linux/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define FSTAB_MAX 65536U
#define MOUNTINFO_MAX (4U*1024U*1024U)
#define MOUNT_LINE_MAX 16384U
#define DIR_FLAGS (O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW)
#define FILE_FLAGS (O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK)
enum { ROOT, PROC, VENDOR, ETC, CONFIG, SOURCE, SEAL, SELF_NS, INIT_NS, MOUNTINFO, FD_COUNT };
struct multios_effective_fstab {
    int fd[FD_COUNT];
    char target[4096];
    struct multios_effective_fstab_report initial;
    struct stat source,seal;
};

static int reject(char *why,size_t n,const char *message) {
    if (why && n) snprintf(why,n,"effective fstab: %s",message);
    return -1;
}
void multios_effective_fstab_close(struct multios_effective_fstab *g) {
    if (!g) return;
    for (size_t i=0;i<FD_COUNT;i++) if (g->fd[i]>=0) close(g->fd[i]);
    free(g);
}
static int same_stat(const struct stat *a,const struct stat *b) {
    return a->st_dev==b->st_dev && a->st_ino==b->st_ino && a->st_mode==b->st_mode &&
        a->st_uid==b->st_uid && a->st_gid==b->st_gid && a->st_nlink==b->st_nlink &&
        a->st_size==b->st_size && a->st_mtim.tv_sec==b->st_mtim.tv_sec &&
        a->st_mtim.tv_nsec==b->st_mtim.tv_nsec && a->st_ctim.tv_sec==b->st_ctim.tv_sec &&
        a->st_ctim.tv_nsec==b->st_ctim.tv_nsec;
}
static int directory(int fd) {
    struct stat st;
    /* Original OS4 vendor/ and vendor/etc/ are root:shell (0:2000).
     * Neither shell nor any other non-owner may modify these directories. */
    return fd<0 || fstat(fd,&st) || !S_ISDIR(st.st_mode) || st.st_uid ||
        (st.st_gid && st.st_gid!=2000) || (st.st_mode&0022) ? -1 : 0;
}
static int magic(int fd,unsigned long wanted) {
    struct statfs fs;return fd<0 || fstatfs(fd,&fs) || (unsigned long)fs.f_type!=wanted ? -1 : 0;
}
/* No fallback for kernels unable to report the opened file's exact mount ID. */
static int mount_id(int fd,uint64_t *id) {
    struct stat st;struct statx sx;memset(&sx,0,sizeof(sx));
    if (fstat(fd,&st) || syscall(SYS_statx,fd,"",AT_EMPTY_PATH|AT_NO_AUTOMOUNT,
            STATX_BASIC_STATS|STATX_MNT_ID,&sx) || !(sx.stx_mask&STATX_MNT_ID) ||
        !sx.stx_mnt_id || sx.stx_ino!=(uint64_t)st.st_ino ||
        sx.stx_dev_major!=major(st.st_dev) || sx.stx_dev_minor!=minor(st.st_dev)) return -1;
    *id=sx.stx_mnt_id;return 0;
}
static int entry_matches(int parent,const char *name,int original,int dir) {
    struct stat old,entry,fresh;uint64_t a,b;
    int fd=openat(parent,name,dir ? DIR_FLAGS : FILE_FLAGS);
    int bad=fd<0 || fstat(original,&old) || fstatat(parent,name,&entry,AT_SYMLINK_NOFOLLOW) ||
        fstat(fd,&fresh) || !same_stat(&old,&entry) || !same_stat(&old,&fresh) ||
        mount_id(original,&a) || mount_id(fd,&b) || a!=b;
    if (fd>=0) close(fd);
    return bad ? -1 : 0;
}
static int read_exact(int fd,void *buffer,size_t n) {
    size_t offset=0;
    while (offset<n) {
        ssize_t got=pread(fd,(char *)buffer+offset,n-offset,(off_t)offset);
        if (got<0 && errno==EINTR) continue;
        if (got<=0) return -1;
        offset+=(size_t)got;
    }
    char extra;ssize_t got;
    do { got=pread(fd,&extra,1,(off_t)n); } while (got<0 && errno==EINTR);
    return got==0 ? 0 : -1;
}
static int namespaces(int proc,int *self_out,int *init_out,struct stat *identity) {
    /* procfs namespace links are magic links: following these two is intentional. */
    /* Identity-only handles: fstat/fstatfs pin nsfs without content reads or
     * setns. O_PATH follows these intentional procfs magic links. */
    int self=openat(proc,"self/ns/mnt",O_PATH|O_CLOEXEC);
    int init=openat(proc,"1/ns/mnt",O_PATH|O_CLOEXEC);
    struct stat a,b;
    int bad=magic(self,NSFS_MAGIC) || magic(init,NSFS_MAGIC) || fstat(self,&a) || fstat(init,&b) ||
        a.st_dev!=b.st_dev || a.st_ino!=b.st_ino;
    if (bad) { if (self>=0) close(self);if (init>=0) close(init);return -1; }
    *self_out=self;*init_out=init;*identity=a;return 0;
}
static int decode_path(const char *token,char *out,size_t n) {
    size_t used=0;
    for (size_t i=0;token[i];i++) {
        unsigned char c=(unsigned char)token[i];
        if (c=='\\') {
            if (!token[i+1] || !token[i+2] || !token[i+3] ||
                token[i+1]<'0' || token[i+1]>'7' || token[i+2]<'0' || token[i+2]>'7' ||
                token[i+3]<'0' || token[i+3]>'7') return -1;
            unsigned value=(unsigned)(token[i+1]-'0')*64+(unsigned)(token[i+2]-'0')*8+(unsigned)(token[i+3]-'0');
            if (!value || value>255) return -1;
            c=(unsigned char)value;i+=3;
        } else if (c<33 || c>126) return -1;
        if (used+1>=n) return -1;
        out[used++]=(char)c;
    }
    out[used]=0;return 0;
}
static int number(const char *text,uint64_t *out) {
    if (!text[0] || strspn(text,"0123456789")!=strlen(text)) return -1;
    errno=0;char *end;unsigned long long value=strtoull(text,&end,10);
    if (errno || *end) return -1;
    *out=value;return 0;
}
static int token_copy(char *out,size_t size,const char *in) {
    char decoded[4096];
    if (strlen(in)>=size || decode_path(in,decoded,sizeof(decoded))) return -1;
    strcpy(out,in);return 0;
}
/* Read the real PID1 stream; match the exact statx mount ID rather than choosing
 * one of potentially stacked mountpoints from string-prefix length. */
static int mount_record(int fd,int source,const char *target,uint64_t wanted,
                        struct multios_effective_fstab_report *report) {
    char *data=malloc(MOUNTINFO_MAX+2U);if (!data) return -1;
    size_t used=0;int bad=0,found=0;struct stat st;
    if (fstat(source,&st) || lseek(fd,0,SEEK_SET)<0) { free(data);return -1; }
    for (;;) {
        ssize_t got=read(fd,data+used,MOUNTINFO_MAX+1U-used);
        if (got<0 && errno==EINTR) continue;
        if (got<0) { bad=1;break; }
        if (!got) break;
        used+=(size_t)got;if (used>MOUNTINFO_MAX) { bad=1;break; }
    }
    if (!used || data[used-1]!='\n') bad=1;
    data[used]=0;
    char *line=data;unsigned rows=0;
    while (!bad && *line) {
        char *end=strchr(line,'\n');
        if (!end || (size_t)(end-line)>MOUNT_LINE_MAX || ++rows>65536) { bad=1;break; }
        *end=0;char *fields[128],*save=NULL;size_t count=0;
        for (char *p=strtok_r(line," ",&save);p;p=strtok_r(NULL," ",&save)) {
            if (count==128) { bad=1;break; }fields[count++]=p;
        }
        uint64_t id;
        if (bad || count<10 || number(fields[0],&id)) { bad=1;break; }
        if (id==wanted) {
            size_t sep=6;while (sep<count && strcmp(fields[sep],"-")) sep++;
            unsigned devmajor,devminor;char trailing;
            char decoded[4096];size_t len;
            if (found++ || sep+4!=count || sscanf(fields[2],"%u:%u%c",&devmajor,&devminor,&trailing)!=2 ||
                devmajor!=major(st.st_dev) || devminor!=minor(st.st_dev) ||
                decode_path(fields[4],decoded,sizeof(decoded)) || decoded[0]!='/' ||
                ((len=strlen(decoded))>1 && (strncmp(target,decoded,len) || (target[len] && target[len]!='/'))) ||
                token_copy(report->mountpoint,sizeof(report->mountpoint),fields[4]) ||
                token_copy(report->mount_root,sizeof(report->mount_root),fields[3]) ||
                token_copy(report->mount_source,sizeof(report->mount_source),fields[sep+2]) ||
                token_copy(report->filesystem,sizeof(report->filesystem),fields[sep+1])) { bad=1;break; }
        }
        line=end+1;
    }
    free(data);return bad || found!=1 ? -1 : 0;
}
static int open_bound(int root,int proc,const char *target,struct multios_effective_fstab **out,
                      struct multios_effective_fstab_report *report,char *why,size_t n) {
    if (out) *out=NULL;
    if (!out || !report || !target || target[0]!='/' || strlen(target)>=4096)
        return reject(why,n,"invalid fixed inputs");
    memset(report,0,sizeof(*report));
    struct multios_effective_fstab *g=malloc(sizeof(*g));
    if (!g) return reject(why,n,"allocation failed");
    for (size_t i=0;i<FD_COUNT;i++) g->fd[i]=-1;
    const char *error="trusted parent directories unavailable";
    g->fd[ROOT]=fcntl(root,F_DUPFD_CLOEXEC,0);g->fd[PROC]=fcntl(proc,F_DUPFD_CLOEXEC,0);
    if (directory(g->fd[ROOT])) goto failed;
    error="real procfs required";
    if (directory(g->fd[PROC]) || magic(g->fd[PROC],PROC_SUPER_MAGIC)) goto failed;
    error="PID1 mount namespace identity differs or is unavailable";struct stat ns;
    if (namespaces(g->fd[PROC],&g->fd[SELF_NS],&g->fd[INIT_NS],&ns)) goto failed;
    report->namespace_dev=(uint64_t)ns.st_dev;report->namespace_ino=(uint64_t)ns.st_ino;
    error="trusted parent directories unavailable";
    g->fd[VENDOR]=openat(g->fd[ROOT],"vendor",DIR_FLAGS);
    if (directory(g->fd[VENDOR])) goto failed;
    g->fd[ETC]=openat(g->fd[VENDOR],"etc",DIR_FLAGS);
    if (directory(g->fd[ETC])) goto failed;
    g->fd[CONFIG]=openat(g->fd[ETC],"multios",DIR_FLAGS);
    if (directory(g->fd[CONFIG])) goto failed;
    g->fd[SEAL]=openat(g->fd[CONFIG],MULTIOS_PRODUCTION_FSTAB_SEAL,FILE_FLAGS);
    struct stat seal,source,after;char expected[65];
    error="root:root 0444 single-link exact SHA256 seal required";
    if (g->fd[SEAL]<0 || fstat(g->fd[SEAL],&seal) || !S_ISREG(seal.st_mode) ||
        seal.st_uid || seal.st_gid || (seal.st_mode&07777)!=0444 || seal.st_nlink!=1 || seal.st_size!=65 ||
        read_exact(g->fd[SEAL],expected,sizeof(expected)) || expected[64]!='\n') goto failed;
    for (size_t i=0;i<64;i++) if (!((expected[i]>='0' && expected[i]<='9') || (expected[i]>='a' && expected[i]<='f'))) goto failed;
    g->fd[SOURCE]=openat(g->fd[ETC],"fstab.qcom",FILE_FLAGS);
    error="root-owned bounded read-only effective fstab FD required";
    if (g->fd[SOURCE]<0 || fstat(g->fd[SOURCE],&source) || !S_ISREG(source.st_mode) || source.st_uid ||
        (source.st_mode&0022) || source.st_size<=0 || source.st_size>FSTAB_MAX) goto failed;
    unsigned char *bytes=malloc((size_t)source.st_size),digest[32];
    if (!bytes) { error="allocation failed";goto failed; }
    int read_failed=read_exact(g->fd[SOURCE],bytes,(size_t)source.st_size);
    if (!read_failed) multios_txn_sha256(bytes,(size_t)source.st_size,digest);
    free(bytes);error="effective fstab full-byte read or SHA256 differs";
    if (read_failed) goto failed;
    for (size_t i=0;i<32;i++) snprintf(report->sha256+2*i,3,"%02x",digest[i]);
    if (memcmp(expected,report->sha256,64)) goto failed;
    report->bytes=(uint64_t)source.st_size;
    error="effective fstab statx mount identity unavailable";
    if (mount_id(g->fd[SOURCE],&report->mount_id)) goto failed;
    g->fd[MOUNTINFO]=openat(g->fd[PROC],"1/mountinfo",FILE_FLAGS);
    error="real PID1 covering mountinfo source unavailable or inconsistent";
    if (magic(g->fd[MOUNTINFO],PROC_SUPER_MAGIC) ||
        mount_record(g->fd[MOUNTINFO],g->fd[SOURCE],target,report->mount_id,report)) goto failed;
    error="effective fstab, seal or parent directory entry changed";
    if (fstat(g->fd[SOURCE],&after) || !same_stat(&source,&after) ||
        fstat(g->fd[SEAL],&after) || !same_stat(&seal,&after) ||
        entry_matches(g->fd[ROOT],"vendor",g->fd[VENDOR],1) ||
        entry_matches(g->fd[VENDOR],"etc",g->fd[ETC],1) ||
        entry_matches(g->fd[ETC],"multios",g->fd[CONFIG],1) ||
        entry_matches(g->fd[ETC],"fstab.qcom",g->fd[SOURCE],0) ||
        entry_matches(g->fd[CONFIG],MULTIOS_PRODUCTION_FSTAB_SEAL,g->fd[SEAL],0)) goto failed;
    struct multios_effective_fstab_report again;memset(&again,0,sizeof(again));
    error="PID1 covering mountinfo source changed";
    if (mount_record(g->fd[MOUNTINFO],g->fd[SOURCE],target,report->mount_id,&again) ||
        strcmp(again.mountpoint,report->mountpoint) || strcmp(again.mount_root,report->mount_root) ||
        strcmp(again.mount_source,report->mount_source) || strcmp(again.filesystem,report->filesystem)) goto failed;
    int self=-1,init=-1;struct stat current;
    error="PID1 mount namespace changed during observation";
    if (namespaces(g->fd[PROC],&self,&init,&current)) goto failed;
    close(self);close(init);
    if (current.st_dev!=ns.st_dev || current.st_ino!=ns.st_ino) goto failed;
    strcpy(g->target,target);g->initial=*report;g->source=source;g->seal=seal;
    *out=g;return 0;
failed:
    multios_effective_fstab_close(g);memset(report,0,sizeof(*report));return reject(why,n,error);
}
int multios_effective_fstab_open(struct multios_effective_fstab **out,
    struct multios_effective_fstab_report *report,char *why,size_t n) {
    /* Root is only an openat anchor; never enumerate its contents. */
    int root=open("/",O_PATH|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW),proc=-1;
    if (root>=0) proc=openat(root,"proc",DIR_FLAGS);
    int rc=open_bound(root,proc,"/vendor/etc/fstab.qcom",out,report,why,n);
    if (root>=0) close(root);
    if (proc>=0) close(proc);
    return rc;
}
int multios_effective_fstab_recheck(struct multios_effective_fstab *g,char *why,size_t n) {
    if (!g) return reject(why,n,"retained initial observation required");
    struct multios_effective_fstab *fresh=NULL;
    struct multios_effective_fstab_report report;
    if (open_bound(g->fd[ROOT],g->fd[PROC],g->target,&fresh,&report,why,n)) return -1;
    const struct multios_effective_fstab_report *old=&g->initial;
    int changed=!same_stat(&g->source,&fresh->source) || !same_stat(&g->seal,&fresh->seal) ||
        strcmp(old->sha256,report.sha256) || old->bytes!=report.bytes || old->mount_id!=report.mount_id ||
        old->namespace_dev!=report.namespace_dev || old->namespace_ino!=report.namespace_ino ||
        strcmp(old->mountpoint,report.mountpoint) || strcmp(old->mount_root,report.mount_root) ||
        strcmp(old->mount_source,report.mount_source) || strcmp(old->filesystem,report.filesystem);
    multios_effective_fstab_close(fresh);
    return changed ? reject(why,n,"final file, seal, mount or namespace differs from initial observation") : 0;
}
#ifdef MULTIOS_EFFECTIVE_FSTAB_HOST_FIXTURE
int multios_effective_fstab_open_fixture(int root,int proc,const char *target,
    struct multios_effective_fstab **out,struct multios_effective_fstab_report *report,char *why,size_t n) {
    return open_bound(root,proc,target,out,report,why,n);
}
int multios_effective_fstab_source_fd(const struct multios_effective_fstab *g) { return g ? g->fd[SOURCE] : -1; }
#endif
