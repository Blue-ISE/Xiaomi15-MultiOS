/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Fixed installation integrity context; never a runtime manifest parser. */
#define _GNU_SOURCE
#include "backup_installation.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(MULTIOS_BACKUP_INSTALLATION_CONFIGURED) && !__has_include("backup_installation_pins.h")
#error explicit Backup installation requires generated pins
#endif
#if __has_include("backup_installation_pins.h")
#include "backup_installation_pins.h"
#endif
#define INSTALLATION_LIMIT 64
struct multios_backup_installation {
    pid_t owner;int root,files[INSTALLATION_LIMIT];size_t count;
    struct stat initial[INSTALLATION_LIMIT];
};
static int installation_fail(char *why,size_t n,const char *message) {
    if (why && n) snprintf(why,n,"Backup installation: %s",message);
    return -1;
}
static void empty_worker(struct multios_backup_worker_spec *s) {
    if (!s) return;
    memset(s,0,sizeof(*s));s->profile_fd=s->metadata_fd=s->tool_fd=s->capsule_fd=s->library_fd=s->maintenance_fd=-1;
}
void multios_backup_installation_close(struct multios_backup_installation *c) {
    if (!c) return;
    for (size_t i=0;i<c->count;i++) if (c->files[i]>=0) close(c->files[i]);
    if (c->root>=0) close(c->root);
    free(c);
}
#ifdef MULTIOS_BACKUP_INSTALLATION_PINS_H
#define PIN_COUNT (sizeof(multios_backup_installation_pins)/sizeof(multios_backup_installation_pins[0]))
#define DIR_FLAGS (O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW)
#define FILE_FLAGS (O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK)
static int installation_directory(int fd) {
    struct stat st;int flags=fcntl(fd,F_GETFL);
    return flags<0 || (flags&O_PATH) || (flags&O_ACCMODE)!=O_RDONLY || fstat(fd,&st) ||
        !S_ISDIR(st.st_mode) || st.st_uid || st.st_gid || (st.st_mode&0022) ? -1 : 0;
}
/* Same root-owned nofollow component walk as the fixed production caller. */
static int installation_file(int root,const char *path) {
    if (!path || !*path || strlen(path)>=256 || *path=='/' || path[strlen(path)-1]=='/' || strstr(path,"//")) return -1;
    char text[256];snprintf(text,sizeof(text),"%s",path);
    int fd=fcntl(root,F_DUPFD_CLOEXEC,3);if (fd<0) return -1;
    char *save=NULL,*part=strtok_r(text,"/",&save);
    while (part) {
        if (!strcmp(part,".") || !strcmp(part,"..")) { close(fd);return -1; }
        char *next=strtok_r(NULL,"/",&save);
        int child=openat(fd,part,next ? DIR_FLAGS : FILE_FLAGS);close(fd);fd=child;
        if (fd<0 || (next && installation_directory(fd))) { if (fd>=0) close(fd);return -1; }
        part=next;
    }
    return fd;
}
static int installation_same(const struct stat *a,const struct stat *b) {
    return a->st_dev==b->st_dev && a->st_ino==b->st_ino && a->st_mode==b->st_mode &&
        a->st_uid==b->st_uid && a->st_gid==b->st_gid && a->st_nlink==b->st_nlink && a->st_size==b->st_size &&
        a->st_mtim.tv_sec==b->st_mtim.tv_sec && a->st_mtim.tv_nsec==b->st_mtim.tv_nsec &&
        a->st_ctim.tv_sec==b->st_ctim.tv_sec && a->st_ctim.tv_nsec==b->st_ctim.tv_nsec;
}
static int installation_executable(const char *path) { return !strncmp(path,"system/bin/",11); }
static int installation_pin(int fd,size_t index,struct stat *out) {
    const struct multios_backup_installation_pin *pin=&multios_backup_installation_pins[index];
    return fstat(fd,out) || !S_ISREG(out->st_mode) || out->st_uid || out->st_gid || out->st_size<0 ||
        (uint64_t)out->st_size!=pin->bytes ||
        multios_backup_pin_file(fd,pin->sha256,installation_executable(pin->path)) ? -1 : 0;
}
static int installation_profile(struct multios_backup_installation *c,char *why,size_t n) {
    int profile=-1,tool=-1,capsule=-1,library=-1,linker=-1;
    for (size_t i=0;i<c->count;i++) {
        const char *path=multios_backup_installation_pins[i].path;
        if (!strcmp(path,"system/etc/multios/thin-a.profile")) profile=(int)i;
        if (!strcmp(path,"system/bin/multios-pdata-tools")) tool=(int)i;
        if (!strcmp(path,"system/bin/multios-backup-python")) capsule=(int)i;
        if (!strcmp(path,"system/lib64/libmultios_backup_pairing_ffi.so")) library=(int)i;
        if (!strcmp(path,"system/bin/linker64")) linker=(int)i;
    }
    if (profile<0 || tool<0 || capsule<0 || library<0 || linker<0) return installation_fail(why,n,"fixed compiled roles missing");
    struct multios_production_profile p;
    if (multios_production_profile_read(c->files[profile],&p,why,n)) return -1;
    return strcmp(p.tool_sha256,multios_backup_installation_pins[tool].sha256) ?
        installation_fail(why,n,"original profile tool pin differs") : 0;
}
/* Private root-FD boundary permits actual ordinary-tree host tests; the public
 * entry below always opens /. No product override macro or argument exists. */
static int installation_open_root(int root,struct multios_backup_installation **out,char *why,size_t n) {
    if (out) *out=NULL;
    if (!out || !why || !n || getuid() || geteuid() || PIN_COUNT<5 || PIN_COUNT>INSTALLATION_LIMIT || installation_directory(root))
        return installation_fail(why,n,"trusted compiled pins and root installation directory required");
    struct multios_backup_installation *c=calloc(1,sizeof(*c));
    if (!c) return installation_fail(why,n,"context allocation unavailable");
    c->root=-1;c->owner=getpid();c->count=PIN_COUNT;
    for (size_t i=0;i<c->count;i++) c->files[i]=-1;
    c->root=fcntl(root,F_DUPFD_CLOEXEC,3);
    if (c->root<0) goto bad;
    for (size_t i=0;i<c->count;i++) {
        for (size_t j=0;j<i;j++) if (!strcmp(multios_backup_installation_pins[i].path,multios_backup_installation_pins[j].path)) goto bad;
        c->files[i]=installation_file(c->root,multios_backup_installation_pins[i].path);
        if (c->files[i]<3 || installation_pin(c->files[i],i,&c->initial[i])) goto bad;
    }
    if (installation_profile(c,why,n)) { multios_backup_installation_close(c);return -1; }
    *out=c;snprintf(why,n,"Backup installation pins opened; no maintenance/physical authority");return 0;
bad:
    multios_backup_installation_close(c);return installation_fail(why,n,"fixed installation path/type/size/mode/hash differs");
}
int multios_backup_installation_open(struct multios_backup_installation **out,char *why,size_t n) {
    if (out) *out=NULL;
    int root=open("/",DIR_FLAGS);if (root<0) return installation_fail(why,n,"fixed installation root unavailable");
    int rc=installation_open_root(root,out,why,n);close(root);return rc;
}
int multios_backup_installation_recheck(struct multios_backup_installation *c,char *why,size_t n) {
    if (!c || !why || !n || getuid() || geteuid() || c->owner!=getpid() || c->count!=PIN_COUNT || installation_directory(c->root))
        return installation_fail(why,n,"live creator installation context required");
    for (size_t i=0;i<c->count;i++) {
        int fresh=installation_file(c->root,multios_backup_installation_pins[i].path);struct stat current,again;
        int bad=fresh<0 || fstat(fresh,&again) || installation_pin(c->files[i],i,&current) ||
            !installation_same(&current,&c->initial[i]) || !installation_same(&current,&again);
        if (fresh>=0) close(fresh);
        if (bad) return installation_fail(why,n,"fixed installation path or pin changed; no operation grant");
    }
    if (installation_profile(c,why,n)) return -1;
    snprintf(why,n,"Backup installation pins consistent; trusted image/namespace still caller responsibility");return 0;
}
int multios_backup_installation_get_worker(struct multios_backup_installation *c,struct multios_backup_worker_spec *s,char *why,size_t n) {
    empty_worker(s);
    if (!s || multios_backup_installation_recheck(c,why,n)) return -1;
    for (size_t i=0;i<c->count;i++) {
        const struct multios_backup_installation_pin *pin=&multios_backup_installation_pins[i];
        if (!strcmp(pin->path,"system/etc/multios/thin-a.profile")) s->profile_fd=c->files[i];
        if (!strcmp(pin->path,"system/bin/multios-pdata-tools")) s->tool_fd=c->files[i];
        if (!strcmp(pin->path,"system/bin/multios-backup-python")) { s->capsule_fd=c->files[i];s->capsule_sha256=pin->sha256; }
        if (!strcmp(pin->path,"system/lib64/libmultios_backup_pairing_ffi.so")) { s->library_fd=c->files[i];s->library_sha256=pin->sha256; }
    }
    return 0;
}
#else
int multios_backup_installation_open(struct multios_backup_installation **out,char *why,size_t n) {
    if (out) *out=NULL;
    return installation_fail(why,n,"explicit reviewed build pins not configured");
}
int multios_backup_installation_recheck(struct multios_backup_installation *c,char *why,size_t n) {
    (void)c;return installation_fail(why,n,"explicit reviewed build pins not configured");
}
int multios_backup_installation_get_worker(struct multios_backup_installation *c,struct multios_backup_worker_spec *s,char *why,size_t n) {
    (void)c;empty_worker(s);return installation_fail(why,n,"explicit reviewed build pins not configured");
}
#endif
