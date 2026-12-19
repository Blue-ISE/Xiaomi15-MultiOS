/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Live kernel observation only. Never query target parameter text or issue a
 * modifying DM command. Success describes two matching snapshots, not a lock. */
#define _GNU_SOURCE
#include "block_graph.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/dm-ioctl.h>
#include <linux/fs.h>
#include <linux/loop.h>
#include <linux/magic.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <sys/utsname.h>
#include <unistd.h>

#define DM_BYTES 16384u
static _Thread_local char multios_block_diag[192];
static int dm_diag(const char *stage,const struct multios_block_node *n) {
    if (n) snprintf(multios_block_diag,sizeof(multios_block_diag),"%s name=%s dev=%u:%u",stage,n->name,major((dev_t)n->dev),minor((dev_t)n->dev));
    else snprintf(multios_block_diag,sizeof(multios_block_diag),"%s",stage);
    return -1;
}
union reply { struct dm_ioctl h;unsigned char bytes[DM_BYTES]; };
static int fail(char *why,size_t size,const char *message) {
    if (why && size) snprintf(why,size,"%s",message);
    return -1;
}
static int text(const char *path,char *out,size_t capacity) {
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if (fd<0) return -1;
    size_t used=0;
    for (;;) {
        ssize_t n=read(fd,out+used,capacity-1-used);
        if (n<0 && errno==EINTR) continue;
        if (n<0) { close(fd);return -1; }
        if (!n) break;
        used+=(size_t)n;
        if (used==capacity-1) { close(fd);errno=EOVERFLOW;return -1; }
    }
    close(fd);out[used]=0;
    if (memchr(out,0,used)) return -1;
    return 0;
}
static int number(const char *path,uint64_t *out) {
    char value[64];
    if (text(path,value,sizeof(value)) || value[0]<'0' || value[0]>'9') return -1;
    errno=0;char *end;unsigned long long n=strtoull(value,&end,10);
    if (errno || (*end && strcmp(end,"\n"))) return -1;
    *out=n;return 0;
}
static int device_text(const char *path,uint64_t *dev) {
    char value[64],extra;unsigned ma,mi;
    if (text(path,value,sizeof(value)) || sscanf(value,"%u:%u %c",&ma,&mi,&extra)!=2) return -1;
    dev_t result=makedev(ma,mi);
    if (major(result)!=ma || minor(result)!=mi || !result) return -1;
    *dev=(uint64_t)result;return 0;
}
static int path_value(char *out,size_t size,const char *root,const char *leaf) {
    int n=snprintf(out,size,"%s/%s",root,leaf);
    return n<0 || (size_t)n>=size ? -1 : 0;
}
static int uevent_field(const char *body,const char *key,char *out,size_t capacity) {
    size_t key_size=strlen(key);unsigned found=0;
    for (const char *p=body;*p;) {
        const char *end=strchr(p,'\n');if (!end) end=p+strlen(p);
        if ((size_t)(end-p)>=key_size+1 && !memcmp(p,key,key_size) && p[key_size]=='=') {
            size_t length=(size_t)(end-p)-key_size-1;
            if (++found!=1 || length>=capacity) return -1;
            memcpy(out,p+key_size+1,length);out[length]=0;
        }
        p=*end ? end+1 : end;
    }
    return 0;
}
static int node_order(const void *a,const void *b) {
    const struct multios_block_node *x=a,*y=b;
    return x->dev<y->dev ? -1 : x->dev>y->dev;
}
static int dev_order(const void *a,const void *b) {
    uint64_t x=*(const uint64_t *)a,y=*(const uint64_t *)b;
    return x<y ? -1 : x>y;
}
static int locate(const struct multios_block_snapshot *s,uint64_t dev) {
    for (size_t i=0;i<s->count;i++) if (s->nodes[i].dev==dev) return (int)i;
    return -1;
}
static int has_entries(const char *path) {
    DIR *dir=opendir(path);if (!dir) return -1;
    struct dirent *entry;int result=0;
    for (;;) {
        errno=0;entry=readdir(dir);
        if (!entry) { if (errno) result=-1;break; }
        if (strcmp(entry->d_name,".") && strcmp(entry->d_name,"..")) { result=1;break; }
    }
    closedir(dir);return result;
}
static int ram_fixture_loop(uint64_t dev) {
#ifdef MULTIOS_BLOCK_RAM_FIXTURE
    struct utsname u;char cmdline[4096];
    if (dev!=(uint64_t)makedev(7,4) || getuid() || geteuid() || uname(&u) || strcmp(u.machine,"aarch64") ||
        text("/proc/cmdline",cmdline,sizeof(cmdline)) || !strstr(cmdline," multios_topology_lab=1 ")) return 0;
    int file=open("/lab/disk",O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    int block=open("/dev/loop4",O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    struct stat a,b;struct statfs fs;struct loop_info64 info;uint64_t bytes=0;int logical=0;
    int valid=file>=0 && block>=0 && !fstat(file,&a) && S_ISREG(a.st_mode) && !a.st_uid && a.st_nlink==1 &&
        a.st_size==268435456 && !fstatfs(file,&fs) && (unsigned long)fs.f_type==TMPFS_MAGIC &&
        !fstat(block,&b) && S_ISBLK(b.st_mode) && (uint64_t)b.st_rdev==dev &&
        !ioctl(block,LOOP_GET_STATUS64,&info) && info.lo_inode==(uint64_t)a.st_ino && info.lo_device==(uint64_t)a.st_dev &&
        !info.lo_rdevice && !info.lo_offset && !info.lo_sizelimit && (info.lo_flags&LO_FLAGS_PARTSCAN) &&
        !ioctl(block,BLKGETSIZE64,&bytes) && bytes==268435456 && !ioctl(block,BLKSSZGET,&logical) && logical==4096;
    if (file>=0) close(file);
    if (block>=0) close(block);
    return valid;
#else
    (void)dev;return 0;
#endif
}
static int loop_node(struct multios_block_node *n) {
    if (strncmp(n->name,"loop",4) || !n->name[4] || strspn(n->name+4,"0123456789")!=strlen(n->name+4))
        return dm_diag("loop-name",n);
    errno=0;char *end;unsigned long number=strtoul(n->name+4,&end,10);
    if (errno || *end || number>UINT32_MAX) return dm_diag("loop-number",n);
    char path[PATH_MAX];snprintf(path,sizeof(path),"/dev/block/%s",n->name);
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    struct stat st;struct loop_info64 info={0};
    int bad=fd<0 || fstat(fd,&st) || !S_ISBLK(st.st_mode) || (uint64_t)st.st_rdev!=n->dev ||
        ioctl(fd,LOOP_GET_STATUS64,&info);
    if (fd>=0) close(fd);
    if (bad) return dm_diag("loop-status",n);
    if (info.lo_number!=number || !info.lo_device || !info.lo_inode || info.lo_rdevice ||
        info.lo_encrypt_type || info.lo_encrypt_key_size || !(info.lo_flags&LO_FLAGS_READ_ONLY) || !n->read_only ||
        n->sectors512>UINT64_MAX/512 || info.lo_offset>UINT64_MAX-n->sectors512*512 ||
        (info.lo_sizelimit && n->sectors512>info.lo_sizelimit/512)) return dm_diag("loop-backing-shape",n);
    n->kind=MULTIOS_BLOCK_LOOP;n->ndeps=1;n->deps[0]=info.lo_device;n->opaque_backing=0;
    n->backing_inode=info.lo_inode;n->loop_offset=info.lo_offset;n->loop_limit=info.lo_sizelimit;n->loop_flags=info.lo_flags;
    return 0;
}
static int physical_nodes(struct multios_block_snapshot *s) {
    DIR *dir=opendir("/sys/class/block");if (!dir) return -1;
    int result=-1;struct dirent *entry;
    for (;;) {
        errno=0;entry=readdir(dir);
        if (!entry) { if (errno) goto done;break; }
        if (entry->d_name[0]=='.') continue;
        if (strchr(entry->d_name,'/') || s->count==MULTIOS_BLOCK_MAX) goto done;
        char link[PATH_MAX],root[PATH_MAX],path[PATH_MAX],event[4096];
        if (snprintf(link,sizeof(link),"/sys/class/block/%s",entry->d_name)>=(int)sizeof(link) ||
            !realpath(link,root) || strncmp(root,"/sys/devices/",13)) goto done;
        struct multios_block_node n={0};
        if (path_value(path,sizeof(path),root,"dev") || device_text(path,&n.dev) ||
            path_value(path,sizeof(path),root,"size") || number(path,&n.sectors512)) goto done;
        if (!n.sectors512) {
            /* Android pre-allocates DM placeholders with an inactive table.
             * Keep them in the inventory; dm_nodes proves no live/backing use. */
            struct stat empty;
            if (path_value(path,sizeof(path),root,"dm")) goto done;
            if (lstat(path,&empty)) { if (errno==ENOENT) continue;goto done; }
        }
        if (strlen(entry->d_name)>=sizeof(n.name)) goto done;
        strcpy(n.name,entry->d_name);
        if (path_value(path,sizeof(path),root,"ro")) goto done;
        uint64_t value;if (number(path,&value) || value>1) goto done;n.read_only=(uint32_t)value;
        if (path_value(path,sizeof(path),root,"partition")) goto done;
        struct stat st;
        if (!lstat(path,&st)) {
            n.kind=MULTIOS_BLOCK_PARTITION;
            if (path_value(path,sizeof(path),root,"start") || number(path,&n.start512) ||
                path_value(path,sizeof(path),root,"uevent") || text(path,event,sizeof(event)) ||
                uevent_field(event,"PARTNAME",n.partname,sizeof(n.partname)) ||
                uevent_field(event,"PARTUUID",n.partuuid,sizeof(n.partuuid))) goto done;
            char parent[PATH_MAX];strcpy(parent,root);char *slash=strrchr(parent,'/');if (!slash) goto done;*slash=0;
            if (path_value(path,sizeof(path),parent,"dev") || device_text(path,&n.parent) ||
                path_value(path,sizeof(path),parent,"queue/logical_block_size") || number(path,&value)) goto done;
        } else {
            if (errno!=ENOENT) goto done;
            if (path_value(path,sizeof(path),root,"dm")) goto done;
            if (!lstat(path,&st)) {
                n.kind=MULTIOS_BLOCK_DM;
                if (path_value(path,sizeof(path),root,"dm/name") || text(path,n.name,sizeof(n.name))) goto done;
                n.name[strcspn(n.name,"\n")]=0;
            } else {
                if (errno!=ENOENT) goto done;
                n.kind=MULTIOS_BLOCK_DISK;
                if (path_value(path,sizeof(path),root,"slaves")) goto done;
                int stacked=has_entries(path);if (stacked<0) goto done;
                n.opaque_backing=(uint32_t)stacked;
                if (path_value(path,sizeof(path),root,"loop")) goto done;
                if (!lstat(path,&st)) { if (!ram_fixture_loop(n.dev) && (stacked || loop_node(&n))) goto done; }
                else if (errno!=ENOENT) goto done;
            }
            if (path_value(path,sizeof(path),root,"queue/logical_block_size") || number(path,&value)) goto done;
        }
        if (value>UINT32_MAX) goto done;
        n.logical_bytes=(uint32_t)value;
        s->nodes[s->count++]=n;
    }
    qsort(s->nodes,s->count,sizeof(s->nodes[0]),node_order);result=0;
done:closedir(dir);return result;
}
static void header(union reply *b,const char *name) {
    memset(b,0,sizeof(*b));b->h.version[0]=DM_VERSION_MAJOR;b->h.version[1]=DM_VERSION_MINOR;b->h.version[2]=DM_VERSION_PATCHLEVEL;
    b->h.data_size=sizeof(*b);b->h.data_start=sizeof(b->h);
    if (name) snprintf(b->h.name,sizeof(b->h.name),"%s",name);
}
static int request(int fd,unsigned long command,union reply *b) {
    /* This explicit allowlist prevents accidental activation/lifecycle reuse. */
    if (command!=DM_LIST_DEVICES && command!=DM_DEV_STATUS && command!=DM_TABLE_DEPS) return -1;
    if (ioctl(fd,command,&b->h) || b->h.data_size<offsetof(struct dm_ioctl,data) || b->h.data_size>sizeof(*b) ||
        b->h.data_start<sizeof(b->h) || b->h.data_start>sizeof(*b) || (b->h.flags&DM_BUFFER_FULL_FLAG) ||
        !memchr(b->h.name,0,sizeof(b->h.name)) || !memchr(b->h.uuid,0,sizeof(b->h.uuid))) return -1;
    return 0;
}
static int inventory(int fd,const struct multios_block_snapshot *s) {
    union reply b;header(&b,NULL);if (request(fd,DM_LIST_DEVICES,&b)) return dm_diag("list-query",NULL);
    unsigned seen[MULTIOS_BLOCK_MAX]={0},count=0;
    size_t offset=b.h.data_start;
    if (offset>b.h.data_size) return dm_diag("list-offset",NULL);
    while (offset<b.h.data_size) {
        if (b.h.data_size-offset<sizeof(struct dm_name_list)) return dm_diag("list-short-row",NULL);
        struct dm_name_list *row=(void *)(b.bytes+offset);
        if (!row->dev) break;
        size_t end=row->next ? offset+row->next : b.h.data_size;
        if (end<=offset || end>b.h.data_size || end-offset<sizeof(*row)+1 ||
            !memchr(row->name,0,end-offset-sizeof(*row)) || (row->next && row->next%8)) return dm_diag("list-row-format",NULL);
        int i=locate(s,row->dev);
        if (i<0) {
            snprintf(multios_block_diag,sizeof(multios_block_diag),"list-missing dev=%u:%u name=%.100s",major((dev_t)row->dev),minor((dev_t)row->dev),row->name);
            return -1;
        }
        if (s->nodes[i].kind!=MULTIOS_BLOCK_DM || seen[i]++ || strcmp(s->nodes[i].name,row->name)) return dm_diag("list-identity",&s->nodes[i]);
        count++;if (!row->next) break;offset=end;
    }
    for (size_t i=0;i<s->count;i++) if (s->nodes[i].kind==MULTIOS_BLOCK_DM && !seen[i]) return dm_diag("list-unseen",&s->nodes[i]);
    (void)count;return 0;
}
static int dm_nodes(int fd,struct multios_block_snapshot *s) {
    if (inventory(fd,s)) return -1;
    for (size_t i=0;i<s->count;i++) if (s->nodes[i].kind==MULTIOS_BLOCK_DM) {
        struct multios_block_node *n=&s->nodes[i];union reply before,b,after;
        header(&before,n->name);if (request(fd,DM_DEV_STATUS,&before)) return dm_diag("status-before",n);
        if (before.h.dev!=n->dev) return dm_diag("status-dev-before",n);
        int empty=!n->sectors512;
        if (empty && ((before.h.flags&(DM_ACTIVE_PRESENT_FLAG|DM_SUSPEND_FLAG)) || before.h.target_count))
            return dm_diag("empty-live-state",n);
        if (!empty || (before.h.flags&DM_INACTIVE_PRESENT_FLAG)) {
            header(&b,n->name);
            if (empty) b.h.flags=DM_QUERY_INACTIVE_TABLE_FLAG;
            if (request(fd,DM_TABLE_DEPS,&b)) return dm_diag("table-deps",n);
            if (b.h.dev!=n->dev) return dm_diag("table-dev",n);
            if (b.h.event_nr!=before.h.event_nr ||
                (b.h.flags&~DM_QUERY_INACTIVE_TABLE_FLAG)!=before.h.flags) return dm_diag("table-event",n);
            if (b.h.data_start>b.h.data_size || b.h.data_size-b.h.data_start<sizeof(struct dm_target_deps)) return dm_diag("table-size",n);
            struct dm_target_deps *deps=(void *)(b.bytes+b.h.data_start);
            if (deps->count>MULTIOS_BLOCK_DEPS || (size_t)deps->count>(b.h.data_size-b.h.data_start-sizeof(*deps))/sizeof(uint64_t)) return dm_diag("table-count",n);
            if (empty && deps->count) return dm_diag("empty-has-backing",n);
            n->ndeps=deps->count;
            for (unsigned k=0;k<n->ndeps;k++) {
                n->deps[k]=deps->dev[k];int child=locate(s,n->deps[k]);
                if (child<0 || !s->nodes[child].sectors512) return dm_diag("table-dep-missing",n);
            }
        }
        qsort(n->deps,n->ndeps,sizeof(n->deps[0]),dev_order);
        header(&after,n->name);
        if (request(fd,DM_DEV_STATUS,&after)) return dm_diag("status-after",n);
        if (before.h.dev!=after.h.dev || before.h.event_nr!=after.h.event_nr) return dm_diag("status-changed",n);
        if (before.h.flags!=after.h.flags || before.h.target_count!=after.h.target_count) return dm_diag("status-flags",n);
        if (((before.h.flags&DM_READONLY_FLAG)!=0)!=n->read_only) return dm_diag("status-ro",n);
        n->active=(before.h.flags&DM_ACTIVE_PRESENT_FLAG)!=0;n->suspended=(before.h.flags&DM_SUSPEND_FLAG)!=0;
        n->inactive=(before.h.flags&DM_INACTIVE_PRESENT_FLAG)!=0;n->event_nr=before.h.event_nr;
    }
    return inventory(fd,s);
}
/* Union every visible task mount view. Android's bootstrap/default APEX
 * namespaces are expected; a different namespace is not evidence of a hidden
 * protected mount. Every block mount still resolves into the same snapshot. */
static int mounts_stream(struct multios_block_snapshot *s,FILE *f) {
    char line[8192];unsigned lines=0;
    while (fgets(line,sizeof(line),f)) {
        unsigned ma,mi;char tail;
        if (++lines>16384 || !strchr(line,'\n') ||
            sscanf(line,"%*u %*u %u:%u%c",&ma,&mi,&tail)!=3 || tail!=' ') return -1;
        if (!ma) continue;
        int i=locate(s,makedev(ma,mi));
        if (i<0) return -1;
        s->nodes[i].mounted=1;
    }
    return ferror(f) ? -1 : 0;
}
struct mount_view { struct stat identity;int pin; };
static int task_mount_views(const char *tgid,struct multios_block_snapshot *s,
                           struct mount_view views[256],unsigned *nviews,unsigned *count) {
    char path[96];
    if (snprintf(path,sizeof(path),"/proc/%s/task",tgid)>=(int)sizeof(path)) return -1;
    DIR *tasks=opendir(path);
    if (!tasks) return errno==ENOENT ? 0 : -1;
    int result=0;struct dirent *entry;
    for (;;) {
        errno=0;entry=readdir(tasks);
        if (!entry) { if (errno) result=-1;break; }
        if (!entry->d_name[0] || strspn(entry->d_name,"0123456789")!=strlen(entry->d_name)) continue;
        if (++*count>16384) { result=-1;break; }
        struct stat before,after;
        if (snprintf(path,sizeof(path),"%s/ns/mnt",entry->d_name)>=(int)sizeof(path)) { result=-1;break; }
        /* O_PATH pins the namespace inode without opening its contents. Keep
         * pins until enumeration ends so deduplicated inode IDs cannot recycle. */
        int pin=openat(dirfd(tasks),path,O_PATH|O_CLOEXEC);
        if (pin<0) { if (errno==ENOENT) continue;result=-1;break; }
        if (fstat(pin,&before)) { close(pin);result=-1;break; }
        unsigned i;
        for (i=0;i<*nviews;i++)
            if (views[i].identity.st_dev==before.st_dev && views[i].identity.st_ino==before.st_ino) break;
        if (i<*nviews) { close(pin);continue; }
        if (*nviews==256) { close(pin);result=-1;break; }
        char info[96];
        if (snprintf(info,sizeof(info),"%s/mountinfo",entry->d_name)>=(int)sizeof(info)) { close(pin);result=-1;break; }
        int fd=openat(dirfd(tasks),info,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
        FILE *f=fd<0 ? NULL : fdopen(fd,"r");
        if (!f) { if (fd>=0) close(fd);close(pin);result=-1;break; }
        int rc=mounts_stream(s,f);fclose(f);
        if (rc || fstatat(dirfd(tasks),path,&after,0) ||
            before.st_dev!=after.st_dev || before.st_ino!=after.st_ino) {
            close(pin);result=-1;break;
        }
        views[*nviews].identity=before;views[(*nviews)++].pin=pin;
    }
    if (result) snprintf(multios_block_diag,sizeof(multios_block_diag),
        "task-mount-view tgid=%.32s path=%.80s errno=%d",tgid,path,errno);
    closedir(tasks);return result;
}
static int namespace_mounts(struct multios_block_snapshot *s) {
    DIR *dir=opendir("/proc");if (!dir) return -1;
    struct mount_view views[256];unsigned nviews=0,count=0,tasks=0;int result=0,init_seen=0;
    struct dirent *entry;
    for (;;) {
        errno=0;entry=readdir(dir);
        if (!entry) { if (errno) result=-1;break; }
        if (!entry->d_name[0] || strspn(entry->d_name,"0123456789")!=strlen(entry->d_name)) continue;
        if (++count>4096) { result=-1;break; }
        if (!strcmp(entry->d_name,"1")) init_seen=1;
        result=task_mount_views(entry->d_name,s,views,&nviews,&tasks);
        if (result) break;
    }
    closedir(dir);
    for (unsigned i=0;i<nviews;i++) close(views[i].pin);
    return result || !init_seen || !nviews ? -1 : 0;
}
static int capture(int fd,struct multios_block_snapshot *s) {
    memset(s,0,sizeof(*s));
    if (physical_nodes(s)) {
        if (!multios_block_diag[0]) dm_diag("physical-node-inventory",NULL);
        return -1;
    }
    if (dm_nodes(fd,s)) return -1;
    for (size_t i=0;i<s->count;i++) if (s->nodes[i].kind==MULTIOS_BLOCK_LOOP) {
        int parent=locate(s,s->nodes[i].deps[0]);
        if (parent<0 || !s->nodes[parent].sectors512) return dm_diag("loop-backing-missing",&s->nodes[i]);
    }
    int rc=namespace_mounts(s);
    if (rc && !multios_block_diag[0]) dm_diag("mount-namespace-inventory",NULL);
    return rc;
}
int multios_block_collect(struct multios_block_snapshot *s,char *why,size_t size) {
    if (!s || !why || !size) return fail(why,size,"snapshot output required");
    memset(s,0,sizeof(*s));multios_block_diag[0]=0;
    int fd=open("/dev/device-mapper",O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);struct stat st;
    if (fd<0) return fail(why,size,"read-only DM control unavailable");
    if (fstat(fd,&st) || !S_ISCHR(st.st_mode) || major(st.st_rdev)!=10 || minor(st.st_rdev)!=236) {
        close(fd);return fail(why,size,"unexpected DM control identity");
    }
    struct multios_block_snapshot *first=calloc(1,sizeof(*first)),*second=calloc(1,sizeof(*second));
    int rc=-1;
    if (!first || !second) fail(why,size,"kernel block snapshot allocation failed");
    else if (capture(fd,first) || capture(fd,second))
        snprintf(why,size,"incomplete kernel block snapshot: %s",multios_block_diag[0] ? multios_block_diag : "unknown");
    else if (memcmp(first,second,sizeof(*first))) fail(why,size,"kernel block snapshot changed between observations");
    else { *s=*first;snprintf(why,size,"two matching read-only snapshots; not a write grant");rc=0; }
    free(first);free(second);close(fd);return rc;
}
