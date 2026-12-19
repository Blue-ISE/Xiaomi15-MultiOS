/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Original readonly UFS selectors shared by activation and Backup maintenance. */
#define _GNU_SOURCE
#include "production_source.h"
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
static int source_fail(char *why,size_t n,const char *message) { snprintf(why,n,"%s",message);return -1; }
static int source_directory(int fd) {
    struct stat st;struct statfs fs;
    return fd<0 || fstat(fd,&st) || !S_ISDIR(st.st_mode) || st.st_uid || st.st_gid || (st.st_mode&0022) ||
        fstatfs(fd,&fs) || (unsigned long)fs.f_type!=TMPFS_MAGIC ? -1 : 0;
}
int multios_production_open_blocks(char *why,size_t n) {
    int dev=open("/dev",O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);
    if (source_directory(dev)) { if (dev>=0) close(dev);return source_fail(why,n,"root /dev tmpfs required"); }
    int blocks=openat(dev,"block",O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);close(dev);
    if (source_directory(blocks)) { if (blocks>=0) close(blocks);return source_fail(why,n,"root block node directory unavailable"); }
    return blocks;
}
static int open_disk(int blocks,const struct multios_production_profile *p,struct multios_disk_report *out,char *why,size_t n,int runtime) {
    int root=open("/sys/class/block",O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);struct statfs fs;
    if (root<0 || fstatfs(root,&fs) || (unsigned long)fs.f_type!=SYSFS_MAGIC) {
        if (root>=0) close(root);
        return source_fail(why,n,"sysfs physical disk inventory unavailable");
    }
    DIR *dir=fdopendir(root);if (!dir) { close(root);return source_fail(why,n,"physical disk inventory unavailable"); }
    int found=-1,broken=0;unsigned entries=0;
    for (;;) {
        errno=0;struct dirent *e=readdir(dir);if (!e) { if (errno) broken=1;break; }
        if (++entries>1024) { broken=1;break; }
        size_t len=strlen(e->d_name);
        if (len<3 || len>63 || strncmp(e->d_name,"sd",2) || strspn(e->d_name,"abcdefghijklmnopqrstuvwxyz0123456789")!=len) continue;
        int fd=openat(blocks,e->d_name,O_RDONLY|O_DIRECT|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
        if (fd<0) {
            if (len==3) fprintf(stderr,"multios disk candidate %s open errno=%d\n",e->d_name,errno);
            continue;
        }
        struct multios_disk_report report;
        int rc=runtime ? multios_disk_read_boot(fd,&p->disk,&report,why,n) :
            multios_disk_read_stable(fd,&p->disk,&report,why,n);
        if (!rc) {
            if (found>=0) { close(fd);broken=1;break; }
            found=fd;*out=report;
        } else {
            if (len==3) fprintf(stderr,"multios disk candidate %s refused: %s\n",e->d_name,why);
            close(fd);
        }
    }
    closedir(dir);
    if (broken || found<0) { if (found>=0) close(found);return source_fail(why,n,"exactly one matching cold UFS/GPT role set required"); }
    return found;
}
int multios_production_open_disk(int blocks,const struct multios_production_profile *p,struct multios_disk_report *out,char *why,size_t n) {
    return open_disk(blocks,p,out,why,n,0);
}
int multios_production_open_boot_disk(int blocks,const struct multios_production_profile *p,struct multios_disk_report *out,char *why,size_t n) {
    return open_disk(blocks,p,out,why,n,1);
}
int multios_production_open_role(int blocks,uint64_t dev,uint64_t bytes,uint32_t logical,char *why,size_t n) {
    char link[128],resolved[PATH_MAX];snprintf(link,sizeof(link),"/sys/dev/block/%u:%u",major((dev_t)dev),minor((dev_t)dev));
    if (!realpath(link,resolved) || strncmp(resolved,"/sys/devices/",13)) return source_fail(why,n,"kernel role device path unavailable");
    const char *name=strrchr(resolved,'/');if (!name || !name[1]) return source_fail(why,n,"kernel role name unavailable");name++;
    int fd=openat(blocks,name,O_RDONLY|O_DIRECT|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);struct stat st;uint64_t size=0;int sector=0,ro=0;
    if (fd<0 || fstat(fd,&st) || !S_ISBLK(st.st_mode) || (uint64_t)st.st_rdev!=dev || ioctl(fd,BLKGETSIZE64,&size) ||
        ioctl(fd,BLKSSZGET,&sector) || ioctl(fd,BLKROGET,&ro) || size!=bytes || sector!=(int)logical || ro) {
        if (fd>=0) close(fd);
        return source_fail(why,n,"stable role FD type/device/geometry/writeability differs");
    }
    return fd;
}
