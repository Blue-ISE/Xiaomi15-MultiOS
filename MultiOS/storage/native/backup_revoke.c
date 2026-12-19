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
#include "backup_revoke.h"
#include "backup_mount.h"
#include "backup_pairing.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/magic.h>
#include <linux/stat.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define RUNTIME "/dev/multios-storage"
#define POINT "backup-mount"
#define AUTHORITY ".multios-current"
#define DEADLINE_MS UINT64_C(10000)
static int fail(char *why,size_t n,const char *message) { if (why && n) snprintf(why,n,"%s",message);return -1; }
static int same(const struct stat *a,const struct stat *b) { return a->st_dev==b->st_dev && a->st_ino==b->st_ino; }
/* Same dev_t/inode cannot distinguish an inherited same-tmpfs bind mount.
 * Reuse the exact opened-FD statx identity check from effective_fstab.c. */
static int mount_id(int fd,uint64_t *id) {
    struct stat st;struct statx sx;memset(&sx,0,sizeof(sx));
    if (fstat(fd,&st) || syscall(SYS_statx,fd,"",AT_EMPTY_PATH|AT_NO_AUTOMOUNT,
            STATX_BASIC_STATS|STATX_MNT_ID,&sx) || !(sx.stx_mask&STATX_MNT_ID) ||
        !sx.stx_mnt_id || sx.stx_ino!=(uint64_t)st.st_ino ||
        sx.stx_dev_major!=major(st.st_dev) || sx.stx_dev_minor!=minor(st.st_dev)) return -1;
    *id=sx.stx_mnt_id;return 0;
}
static int private_dir(int fd,unsigned long magic,struct stat *st) {
    struct statfs fs;int flags=fcntl(fd,F_GETFL);
    return flags<0 || (flags&O_PATH) || (flags&O_ACCMODE)!=O_RDONLY || fstat(fd,st) ||
        !S_ISDIR(st->st_mode) || st->st_uid || (st->st_mode&07777)!=0700 || !st->st_nlink ||
        fstatfs(fd,&fs) || (unsigned long)fs.f_type!=magic ? -1 : 0;
}
static int empty_directory(int fd) {
    int copy=fcntl(fd,F_DUPFD_CLOEXEC,3);if (copy<0) return -1;
    DIR *dir=fdopendir(copy);if (!dir) { close(copy);return -1; }
    rewinddir(dir);int rc=0;
    for (;;) {
        errno=0;struct dirent *entry=readdir(dir);
        if (!entry) { if (errno) rc=-1;break; }
        if (strcmp(entry->d_name,".") && strcmp(entry->d_name,"..")) { rc=-1;break; }
    }
    closedir(dir);return rc;
}
static int backup_fd(int fd,const struct multios_production_profile *p,const struct multios_disk_report *r) {
    int flags=fcntl(fd,F_GETFL),logical=0,ro=0;struct stat st;uint64_t bytes=0;
    return fd<3 || flags<0 || (flags&O_PATH) || (flags&O_ACCMODE)!=O_RDONLY || !(flags&O_DIRECT) ||
        fstat(fd,&st) || !S_ISBLK(st.st_mode) || !r->role_devs[2] || (uint64_t)st.st_rdev!=r->role_devs[2] ||
        r->role_devs[2]==r->role_devs[0] || r->role_devs[2]==r->role_devs[1] ||
        !p->disk.gpt.roles[2].sectors512 || p->disk.gpt.roles[2].sectors512>UINT64_MAX/512 ||
        ioctl(fd,BLKGETSIZE64,&bytes) || bytes!=p->disk.gpt.roles[2].sectors512*512 ||
        ioctl(fd,BLKSSZGET,&logical) || logical!=(int)p->disk.identity.logical ||
        (logical!=512 && logical!=4096) || ioctl(fd,BLKROGET,&ro) || ro ? -1 : 0;
}
static int milliseconds(uint64_t *out) {
    struct timespec t;if (clock_gettime(CLOCK_MONOTONIC,&t) || t.tv_sec<0 || (uint64_t)t.tv_sec>UINT64_MAX/1000) return -1;
    *out=(uint64_t)t.tv_sec*1000+(uint64_t)t.tv_nsec/1000000;return 0;
}
/* Called only after fork; all namespace mutations stay in this child. */
static int mount_execute(int source,const struct stat *anchor,const struct multios_disk_report *r,
    multios_backup_mount_callback callback,void *context,char *why,size_t n) {
    int parent=-1,point=-1,root=-1,authority=-1,mounted=0,rc=-1;struct stat before,st;
    uint64_t parent_mount=0,point_mount=0;
    char target[80],device[80];
    if (unshare(CLONE_NEWNS) || mount(NULL,"/",NULL,MS_REC|MS_PRIVATE,NULL))
        return fail(why,n,"private Backup mount namespace unavailable");
    /* Reopen AFTER namespace cloning: an inherited target FD could refer to
     * a mount outside the child's new namespace. Source FD pins only the bdev. */
    parent=open(RUNTIME,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    if (parent<0 || private_dir(parent,TMPFS_MAGIC,&st) || !same(anchor,&st) || mount_id(parent,&parent_mount)) {
        fail(why,n,"fixed private tmpfs Backup parent changed");goto done;
    }
    if (mkdirat(parent,POINT,0700) && errno!=EEXIST) { fail(why,n,"Backup mountpoint unavailable");goto done; }
    point=openat(parent,POINT,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    if (point<0 || private_dir(point,TMPFS_MAGIC,&before) || before.st_dev!=anchor->st_dev || empty_directory(point)) {
        fail(why,n,"Backup mountpoint must be empty private tmpfs; preserve residual objects");goto done;
    }
    if (mount_id(point,&point_mount) || point_mount!=parent_mount) {
        fail(why,n,"Backup mountpoint mount identity differs from parent; preserve existing mount");goto done;
    }
    close(point);point=-1;
    snprintf(target,sizeof(target),"/proc/self/fd/%d/" POINT,parent);
    snprintf(device,sizeof(device),"/proc/self/fd/%d",source);
    const char *options="nodiscard";
#ifdef MULTIOS_PRODUCTION_VENDOR
    options="nodiscard,fscontext=u:object_r:vendor_multios_backup_fs:s0,"
        "context=u:object_r:vendor_multios_backup_file:s0";
#endif
    if (mount(device,target,"ext4",MS_NOSUID|MS_NODEV|MS_NOEXEC,options)) {
        fail(why,n,"verified independent Backup ext4 mount failed; no format or repair");goto done;
    }
    mounted=1;root=openat(parent,POINT,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    struct statfs fs;
    if (root<0 || fstat(root,&st) || !S_ISDIR(st.st_mode) || st.st_uid || (st.st_mode&0022) ||
        (uint64_t)st.st_dev!=r->role_devs[2] || fstatfs(root,&fs) || (unsigned long)fs.f_type!=EXT4_SUPER_MAGIC) {
        fail(why,n,"mounted Backup filesystem device/type/root differs");goto done;
    }
    if ((mkdirat(root,AUTHORITY,0700) && errno!=EEXIST) || fsync(root)) {
        fail(why,n,"Backup authority directory naming not durable");goto done;
    }
    authority=openat(root,AUTHORITY,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    if (authority<0) { fail(why,n,"Backup authority directory unavailable");goto done; }
    if (callback(root,authority,r->role_devs[2],context,why,n)) goto done;
    close(authority);authority=-1;close(root);root=-1;
    if (umount2(target,0)) { fail(why,n,"Backup ordinary unmount not confirmed; refuse activation");goto done; }
    mounted=0;point=openat(parent,POINT,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    if (point<0 || private_dir(point,TMPFS_MAGIC,&st) || !same(&st,&before) || empty_directory(point) ||
        mount_id(point,&point_mount) || point_mount!=parent_mount) {
        fail(why,n,"Backup mountpoint did not return to original empty tmpfs directory");goto done;
    }
    snprintf(why,n,"Backup maintenance callback completed and ordinarily unmounted; full cold recheck still required");rc=0;
done:
    if (authority>=0) close(authority);
    if (root>=0) close(root);
    if (point>=0) close(point);
    if (mounted && umount2(target,0)) rc=-1;
    if (parent>=0) close(parent);
    return rc;
}
int multios_backup_mount_run(int backup,const struct multios_production_profile *p,const struct multios_disk_report *r,
    multios_backup_mount_callback callback,void *context,uint32_t deadline_ms,char *why,size_t n) {
    if (!callback || deadline_ms<1000 || deadline_ms>120000)
        return fail(why,n,"fixed compiled Backup callback/deadline 1000..120000ms required");
    if (!why || !n || !p || !r || getuid() || geteuid() || backup_fd(backup,p,r))
        return fail(why,n,"exact readonly DIRECT independent Backup role FD required");
    int source=fcntl(backup,F_DUPFD_CLOEXEC,3);int parent=open(RUNTIME,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    struct stat anchor;uint64_t start=0;
    if (source<0 || parent<0 || private_dir(parent,TMPFS_MAGIC,&anchor) || milliseconds(&start) || start>UINT64_MAX-deadline_ms) {
        if (source>=0) close(source);
        if (parent>=0) close(parent);
        return fail(why,n,"private tmpfs runtime/monotonic deadline required for Backup maintenance");
    }
    close(parent);int pipefd[2];
    if (pipe2(pipefd,O_CLOEXEC|O_NONBLOCK)) { close(source);return fail(why,n,"Backup supervisor pipe unavailable"); }
    pid_t owner=getpid(),child=fork();
    if (!child) {
        close(pipefd[0]);char message[512]="Backup child failed before maintenance callback";
        int rc=prctl(PR_SET_PDEATHSIG,SIGKILL) || getppid()!=owner;
        if (!rc) rc=mount_execute(source,&anchor,r,callback,context,message,sizeof(message));
        ssize_t sent;do { sent=write(pipefd[1],message,strlen(message)); } while (sent<0 && errno==EINTR);
        close(pipefd[1]);close(source);_exit(rc || sent<=0 ? 1 : 0);
    }
    close(pipefd[1]);close(source);
    if (child<0) { close(pipefd[0]);return fail(why,n,"Backup child unavailable"); }
    int status=0,finished=0;
    for (;;) {
        pid_t got=waitpid(child,&status,WNOHANG);
        if (got==child) { finished=1;break; }
        if (got<0 && errno!=EINTR) break;
        uint64_t now;if (milliseconds(&now) || now-start>=deadline_ms) break;
        struct timespec pause={.tv_nsec=20000000};nanosleep(&pause,NULL);
    }
    if (!finished) {
        kill(child,SIGKILL);(void)waitpid(child,&status,WNOHANG);close(pipefd[0]);
        return fail(why,n,"Backup child deadline/status failed; no cleanup or activation claim");
    }
    char message[512]={0};ssize_t got=read(pipefd[0],message,sizeof(message)-1);close(pipefd[0]);
    if (!WIFEXITED(status) || WEXITSTATUS(status) || got<=0)
        return fail(why,n,got>0 ? message : "Backup child failed without confirmed callback/unmount");
    snprintf(why,n,"%s",message);return 0;
}
static int revoke_callback(int root,int authority,uint64_t device,void *context,char *why,size_t n) {
    (void)root;struct multios_backup_pairing *pairing=NULL;
    int rc=multios_backup_pairing_open_at(authority,device,context,&pairing,why,n);
    if (!rc) rc=multios_backup_pairing_revoke(pairing,why,n);
    multios_backup_pairing_close(pairing);return rc;
}
int multios_backup_revoke(int backup,const struct multios_production_profile *p,const struct multios_disk_report *r,char *why,size_t n) {
    if (!p) return fail(why,n,"exact readonly DIRECT independent Backup role FD required");
    struct multios_backup_pairing_expected e={0};
    memcpy(e.config_id,p->transaction.config_id,sizeof(e.config_id));
    memcpy(e.profile_sha256,p->transaction.profile_sha256,sizeof(e.profile_sha256));
    int rc=multios_backup_mount_run(backup,p,r,revoke_callback,&e,(uint32_t)DEADLINE_MS,why,n);
    if (!rc) snprintf(why,n,"Backup pairing revoked and ordinarily unmounted; full cold recheck still required");
    return rc;
}
