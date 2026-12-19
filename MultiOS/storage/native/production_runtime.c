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
#include "production_activation.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <unistd.h>

static int fail(char *why,size_t n,const char *message) {
    if (why && n) snprintf(why,n,"%s",message);
    return -1;
}
static int root_tmpfs(int fd,int directory) {
    struct stat st;struct statfs fs;
    return fstat(fd,&st) || fstatfs(fd,&fs) || (unsigned long)fs.f_type!=TMPFS_MAGIC || st.st_uid || st.st_gid ||
        (st.st_mode&0022) || (directory ? !S_ISDIR(st.st_mode) : !S_ISREG(st.st_mode)) ? -1 : 0;
}
static int kernel_sysfs(int fd,int directory) {
    struct stat st;struct statfs fs;
    return fd<0 || fstat(fd,&st) || fstatfs(fd,&fs) || (unsigned long)fs.f_type!=SYSFS_MAGIC ||
        st.st_uid || st.st_gid || (directory ? !S_ISDIR(st.st_mode) || (st.st_mode&0022) :
        !S_ISREG(st.st_mode) || (st.st_mode&0222)) ? -1 : 0;
}
int multios_production_kernel_capacity_fd(int fd,char *why,size_t n) {
    int flags=fcntl(fd,F_GETFL);
    if (flags<0 || (flags&O_ACCMODE)!=O_RDONLY || (flags&O_PATH) || kernel_sysfs(fd,0))
        return fail(why,n,"readonly root sysfs checkpoint kernel version required");
    static const char expected[]=MULTIOS_CAPACITY_KERNEL_VERSION "\n";
    char body[sizeof(expected)],extra;ssize_t got,end;
    do { got=pread(fd,body,sizeof(body),0); } while (got<0 && errno==EINTR);
    if (got!=(ssize_t)sizeof(expected)-1 || memcmp(body,expected,sizeof(expected)-1))
        return fail(why,n,"running thin kernel checkpoint version differs");
    do { end=pread(fd,&extra,1,got); } while (end<0 && errno==EINTR);
    if (end) return fail(why,n,"running thin kernel checkpoint version has trailing data");
    if (why && n) snprintf(why,n,"trusted-build checkpoint kernel version observed; capacity prerequisites remain separate");
    return 0;
}
int multios_production_kernel_capacity(char *why,size_t n) {
    int dir=open("/sys",O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);
    if (kernel_sysfs(dir,1)) {
        if (dir>=0) close(dir);
        return fail(why,n,"root sysfs checkpoint kernel inventory unavailable");
    }
    static const char *const parts[]={"module","dm_thin_pool"};
    for (unsigned i=0;i<sizeof(parts)/sizeof(parts[0]);i++) {
        int child=openat(dir,parts[i],O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);close(dir);
        if (kernel_sysfs(child,1)) {
            if (child>=0) close(child);
            return fail(why,n,"running thin kernel checkpoint module unavailable");
        }
        dir=child;
    }
    int fd=openat(dir,"version",O_RDONLY|O_CLOEXEC|O_NOFOLLOW);close(dir);
    if (fd<0) return fail(why,n,"running thin kernel lacks required checkpoint version");
    int rc=multios_production_kernel_capacity_fd(fd,why,n);close(fd);return rc;
}
int multios_production_maintenance(char *why,size_t n) {
    int dev=open("/dev",O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);
    if (dev<0) return fail(why,n,"root tmpfs /dev required for maintenance exclusion");
    int result=multios_production_maintenance_at(dev,why,n);close(dev);return result;
}
int multios_production_maintenance_at(int dev,char *why,size_t n) {
    if (root_tmpfs(dev,1)) return fail(why,n,"root tmpfs parent required for maintenance exclusion");
    if (mkdirat(dev,"multios-storage",0700) && errno!=EEXIST) return fail(why,n,"maintenance directory unavailable");
    int dir=openat(dev,"multios-storage",O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);
    struct stat st;
    if (dir<0 || root_tmpfs(dir,1) || fstat(dir,&st) || (st.st_mode&07777)!=0700) {
        if (dir>=0) close(dir);
        return fail(why,n,"private root maintenance directory required");
    }
    int fd=openat(dir,"maintenance.lock",O_RDWR|O_CLOEXEC|O_CREAT|O_NOFOLLOW,0600);struct stat path;
    if (fd<0 || root_tmpfs(fd,0) || fstat(fd,&st) || (st.st_mode&07777)!=0600 || st.st_nlink!=1 || st.st_size ||
        fstatat(dir,"maintenance.lock",&path,AT_SYMLINK_NOFOLLOW) || path.st_dev!=st.st_dev || path.st_ino!=st.st_ino ||
        flock(fd,LOCK_EX|LOCK_NB)) {
        if (fd>=0) close(fd);
        close(dir);return fail(why,n,"maintenance lock invalid or busy; preserve all objects");
    }
    close(dir);return fd;
}
static int relation(uint64_t device,const char *kind,const uint64_t *expected,unsigned count,char *why,size_t n) {
    char path[160];snprintf(path,sizeof(path),"/sys/dev/block/%u:%u/%s",major((dev_t)device),minor((dev_t)device),kind);
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);struct statfs fs;
    if (fd<0 || fstatfs(fd,&fs) || (unsigned long)fs.f_type!=SYSFS_MAGIC) {
        if (fd>=0) close(fd);
        return fail(why,n,"real sysfs DM holder/slave directory unavailable");
    }
    DIR *dir=fdopendir(fd);if (!dir) { close(fd);return fail(why,n,"holder inventory unavailable"); }
    unsigned mask=0,entries=0;int rc=0;
    for (;;) {
        errno=0;struct dirent *entry=readdir(dir);
        if (!entry) { if (errno) rc=-1;break; }
        if (!strcmp(entry->d_name,".") || !strcmp(entry->d_name,"..")) continue;
        if (++entries>64 || strlen(entry->d_name)>64 || strspn(entry->d_name,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")!=strlen(entry->d_name)) { rc=-1;break; }
        char leaf[96],body[64];snprintf(leaf,sizeof(leaf),"%s/dev",entry->d_name);
        int value=openat(dirfd(dir),leaf,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);struct statfs valuefs;
        if (value<0 || fstatfs(value,&valuefs) || (unsigned long)valuefs.f_type!=SYSFS_MAGIC) { if (value>=0) close(value);rc=-1;break; }
        ssize_t got=read(value,body,sizeof(body)-1);close(value);
        if (got<=0 || got>=(ssize_t)sizeof(body)-1) { rc=-1;break; }body[got]=0;
        unsigned ma,mi;char extra;
        if (memchr(body,0,(size_t)got) || sscanf(body,"%u:%u %c",&ma,&mi,&extra)!=2) { rc=-1;break; }
        uint64_t dev=(uint64_t)makedev(ma,mi);unsigned index;
        for (index=0;index<count;index++) if (dev==expected[index]) break;
        if (index==count || (mask&(1u<<index))) { rc=-1;break; }mask|=1u<<index;
    }
    closedir(dir);
    if (rc || mask!=((1u<<count)-1)) return fail(why,n,"actual DM holder/slave set differs; preserve all objects");
    return 0;
}
int multios_production_holders(const struct multios_disk_report *r,const struct multios_existing_result *a,char *why,size_t n) {
    if (!r || !a || !a->mappings_verified || !a->objects[0].dev || !a->objects[1].dev ||
        a->objects[0].dev==a->objects[1].dev) return fail(why,n,"verified created DM objects required for holder observation");
    uint64_t pool=a->objects[0].dev,thin=a->objects[1].dev;
    for (unsigned pass=0;pass<2;pass++) {
        if (relation(r->role_devs[0],"holders",&pool,1,why,n) || relation(r->role_devs[1],"holders",&pool,1,why,n) ||
            (r->role_devs[2] && relation(r->role_devs[2],"holders",NULL,0,why,n)) || relation(pool,"slaves",r->role_devs,2,why,n) ||
            relation(pool,"holders",&thin,1,why,n) || relation(thin,"slaves",&pool,1,why,n) ||
            relation(thin,"holders",NULL,0,why,n)) return -1;
    }
    snprintf(why,n,"actual Metadata/Data -> Pool -> A holders observed twice; no root lease");return 0;
}
int multios_production_publish_at(int parent,uint64_t device,char *why,size_t n) {
    if (!device || root_tmpfs(parent,1)) return fail(why,n,"pinned root tmpfs mapper directory and DM device required");
    /* Stock vold resolves the fstab path and recognizes DM by /dev/block/dm-N.
     * A second mknod for the same dev_t loses that name. Reuse ueventd's real
     * node and its symlink; never create or replace an entry. Hold the root
     * tmpfs directory FD and verify the target before/after. */
    int blocks=openat(parent,"..",O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);
    if (blocks<0 || root_tmpfs(blocks,1)) {
        if (blocks>=0) close(blocks);
        return fail(why,n,"trusted block parent required for canonical DM alias");
    }
    char canonical[48],target[52],absolute[64],value[64];struct stat before,after,link;
    snprintf(canonical,sizeof(canonical),"dm-%u",minor((dev_t)device));
    snprintf(target,sizeof(target),"../%s",canonical);
    snprintf(absolute,sizeof(absolute),"/dev/block/%s",canonical);
    int observed=-1;
    /* DM creation and the normal ueventd publication can finish independently. */
    for (unsigned attempt=0;attempt<100;attempt++) {
        observed=fstatat(blocks,canonical,&before,AT_SYMLINK_NOFOLLOW);
        if (!observed || errno!=ENOENT) break;
        usleep(20000);
    }
    if (observed || !S_ISBLK(before.st_mode) || before.st_uid || before.st_gid ||
        (before.st_mode&07777)!=0600 || (uint64_t)before.st_rdev!=device) {
        close(blocks);
        return fail(why,n,"canonical ueventd DM node unavailable or identity/permissions differ");
    }
    for (unsigned attempt=0;attempt<100;attempt++) {
        observed=fstatat(parent,MULTIOS_PRODUCTION_MAPPER_NAME,&link,AT_SYMLINK_NOFOLLOW);
        if (!observed || errno!=ENOENT) break;
        usleep(20000);
    }
    ssize_t bytes=readlinkat(parent,MULTIOS_PRODUCTION_MAPPER_NAME,value,sizeof(value)-1);
    if (bytes>=0) value[bytes]=0;
    int invalid=observed || bytes<0 || (strcmp(value,target) && strcmp(value,absolute)) ||
        !S_ISLNK(link.st_mode) || link.st_uid || link.st_gid ||
        fstatat(parent,MULTIOS_PRODUCTION_MAPPER_NAME,&after,0) || after.st_dev!=before.st_dev ||
        after.st_ino!=before.st_ino || after.st_rdev!=before.st_rdev || after.st_mode!=before.st_mode ||
        after.st_uid || after.st_gid;
    close(blocks);
    if (invalid) return fail(why,n,"fixed mapper alias verification failed; preserve objects and node");
    return 0;
}
