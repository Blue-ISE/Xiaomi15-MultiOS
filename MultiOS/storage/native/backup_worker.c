/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Fixed native bridge from the original private mount to a fresh interpreter. */
#define _GNU_SOURCE
#include "backup_worker.h"
#include "txn_hash.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/close_range.h>
#include <linux/magic.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAINTENANCE "/dev/multios-storage/maintenance.lock"
#define ARTIFACT_MAX (UINT64_C(512)*1024*1024)
static int fail(char *why,size_t n,const char *message) {
    if (why && n) snprintf(why,n,"%s",message);
    return -1;
}
static int readonly(int fd) {
    int flags=fcntl(fd,F_GETFL);
    return fd<3 || flags<0 || (flags&O_PATH) || (flags&O_ACCMODE)!=O_RDONLY ? -1 : 0;
}
/* This native bridge is called from a dedicated single-threaded maintenance
 * process. A snapshot is not a barrier: caller must not start concurrent
 * threads until return. Never fork a live GUI/CPython runtime into this path. */
static int single_thread(void) {
    int fd=open("/proc/self/task",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);struct statfs fs;
    if (fd<0) return -1;
    if (fstatfs(fd,&fs) || (unsigned long)fs.f_type!=PROC_SUPER_MAGIC) { close(fd);return -1; }
    DIR *dir=fdopendir(fd);if (!dir) { close(fd);return -1; }
    unsigned count=0;int rc=0;
    for (;;) {
        errno=0;struct dirent *entry=readdir(dir);
        if (!entry) { if (errno) rc=-1;break; }
        if (!strcmp(entry->d_name,".") || !strcmp(entry->d_name,"..")) continue;
        if (!*entry->d_name || strspn(entry->d_name,"0123456789")!=strlen(entry->d_name) || ++count>1) { rc=-1;break; }
    }
    closedir(dir);return rc || count!=1 ? -1 : 0;
}
static int sha_text(const char *s) {
    return !s || strnlen(s,65)!=64 || strspn(s,"0123456789abcdef")!=64 ||
        strspn(s,"0")==64 ? -1 : 0;
}
/* Reuse the original cold tool's mmap+txn SHA approach, no second hash code. */
int multios_backup_pin_file(int fd,const char *expected,int executable) {
    struct stat st,after;
    if (readonly(fd) || sha_text(expected) || fstat(fd,&st) || !S_ISREG(st.st_mode) ||
        st.st_uid || st.st_nlink!=1 || (st.st_mode&0222) ||
        (executable && !(st.st_mode&0100)) || st.st_size<=0 || (uint64_t)st.st_size>ARTIFACT_MAX) return -1;
    void *data=mmap(NULL,(size_t)st.st_size,PROT_READ,MAP_PRIVATE,fd,0);
    if (data==MAP_FAILED) return -1;
    unsigned char digest[32];char hex[65];static const char alphabet[]="0123456789abcdef";
    multios_txn_sha256(data,(size_t)st.st_size,digest);munmap(data,(size_t)st.st_size);
    for (unsigned i=0;i<32;i++) { hex[i*2]=alphabet[digest[i]>>4];hex[i*2+1]=alphabet[digest[i]&15]; }
    hex[64]=0;
    return strcmp(hex,expected) || fstat(fd,&after) || st.st_dev!=after.st_dev || st.st_ino!=after.st_ino ||
        st.st_size!=after.st_size || st.st_mtim.tv_sec!=after.st_mtim.tv_sec ||
        st.st_mtim.tv_nsec!=after.st_mtim.tv_nsec || st.st_ctim.tv_sec!=after.st_ctim.tv_sec ||
        st.st_ctim.tv_nsec!=after.st_ctim.tv_nsec ? -1 : 0;
}
static int maintenance(int fd) {
    int flags=fcntl(fd,F_GETFL);struct stat a,b;struct statfs fs;
    if (fd<3 || flags<0 || (flags&O_PATH) || (flags&O_ACCMODE)!=O_RDWR || fstat(fd,&a) ||
        !S_ISREG(a.st_mode) || a.st_uid || a.st_gid || a.st_nlink!=1 || a.st_size ||
        (a.st_mode&07777)!=0600 || fstatfs(fd,&fs) || (unsigned long)fs.f_type!=TMPFS_MAGIC) return -1;
    int independent=open(MAINTENANCE,O_RDWR|O_CLOEXEC|O_NOFOLLOW);
    if (independent<0) return -1;
    int rc=fstat(independent,&b) || a.st_dev!=b.st_dev || a.st_ino!=b.st_ino;
    if (!rc) {
        int acquired=flock(independent,LOCK_EX|LOCK_NB);int saved=errno;
        rc=!acquired || (saved!=EAGAIN && saved!=EWOULDBLOCK);
    }
    close(independent);return rc ? -1 : 0;
}
static int validate(const struct multios_production_profile *p,const struct multios_backup_worker_spec *s,char *why,size_t n) {
    if (!p || !s || getuid() || geteuid() || single_thread())
        return fail(why,n,"dedicated single-thread root Backup worker caller required");
    int fds[]={s->profile_fd,s->metadata_fd,s->tool_fd,s->capsule_fd,s->library_fd,s->maintenance_fd};
    for (unsigned i=0;i<6;i++) {
        if (fds[i]<3 || fcntl(fds[i],F_GETFD)<0) return fail(why,n,"live distinct worker FDs required");
        for (unsigned j=0;j<i;j++) if (fds[i]==fds[j]) return fail(why,n,"aliased worker FD numbers refused");
    }
    struct multios_production_profile original;
    if (multios_production_profile_read(s->profile_fd,&original,why,n) || memcmp(&original,p,sizeof(original)))
        return fail(why,n,"worker profile differs from original authenticated parser result");
    struct stat st;struct statfs fs;
    if (readonly(s->metadata_fd) || fstat(s->metadata_fd,&st) || !S_ISREG(st.st_mode) || st.st_uid ||
        st.st_nlink!=1 || (st.st_mode&07777)!=0444 || st.st_size<0 ||
        (uint64_t)st.st_size!=p->thin.metadata_bytes || fstatfs(s->metadata_fd,&fs) ||
        (unsigned long)fs.f_type!=TMPFS_MAGIC || maintenance(s->maintenance_fd))
        return fail(why,n,"immutable complete RAM export and continuously held native maintenance required");
    if (multios_backup_pin_file(s->capsule_fd,s->capsule_sha256,1) || multios_backup_pin_file(s->library_fd,s->library_sha256,0) ||
        multios_backup_pin_file(s->tool_fd,p->tool_sha256,1))
        return fail(why,n,"authenticated capsule/library/profile tool pin differs");
    return 0;
}
/* Only called from the original mount child; no interpreter state is used. */
static int worker_callback(int root,int authority,uint64_t device,void *context,char *why,size_t n) {
    const struct multios_backup_worker_spec *s=context;
    int fds[]={s->profile_fd,s->metadata_fd,root,authority,s->tool_fd,s->library_fd,s->maintenance_fd};
    char numbers[8][32];char *argv[12]={"backup-python","--multios-backup-worker-v1"};
    for (unsigned i=0;i<7;i++) { snprintf(numbers[i],sizeof(numbers[i]),"%d",fds[i]);argv[i+2]=numbers[i]; }
    snprintf(numbers[7],sizeof(numbers[7]),"%llu",(unsigned long long)device);argv[9]=numbers[7];
    argv[10]=(char *)s->library_sha256;
    char *env[]={"PATH=/system/bin","LD_LIBRARY_PATH=/system/lib64/bootstrap:/system/lib64",NULL};
    pid_t owner=getpid(),child=fork();
    if (!child) {
        if (prctl(PR_SET_PDEATHSIG,SIGKILL) || getppid()!=owner ||
            syscall(SYS_close_range,3u,~0u,CLOSE_RANGE_CLOEXEC)) _exit(125);
        for (unsigned i=0;i<7;i++) if (fcntl(fds[i],F_SETFD,0)) _exit(125);
        if (fcntl(s->capsule_fd,F_SETFD,0)) _exit(125);
        fexecve(s->capsule_fd,argv,env);_exit(126);
    }
    if (child<0) return fail(why,n,"fresh Backup worker fork unavailable");
    int status=0;pid_t got;
    do { got=waitpid(child,&status,0); } while (got<0 && errno==EINTR);
    if (got!=child || !WIFEXITED(status) || WEXITSTATUS(status))
        return fail(why,n,"fresh Backup worker failed; preserve version/seal evidence without permission");
    return 0;
}
int multios_backup_worker_run(int backup,const struct multios_production_profile *p,const struct multios_disk_report *r,
    const struct multios_backup_worker_spec *s,uint32_t deadline,char *why,size_t n) {
    if (!why || !n || !r || validate(p,s,why,n)) return -1;
    return multios_backup_mount_run(backup,p,r,worker_callback,(void *)s,deadline,why,n);
}
