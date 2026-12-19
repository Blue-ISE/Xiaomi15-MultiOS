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
#include "shared_boot.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/magic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>

#define BODY_MAX 2048
static int fail(char *why,size_t n,const char *text) {
    if (why && n) snprintf(why,n,"%s",text);
    return -1;
}
static int hex(const char *s,size_t length) {
    return strlen(s)==length && strspn(s,"0123456789abcdef")==length;
}
static int uuid(const char *s) {
    if (!s || strnlen(s,37)!=36) return 0;
    unsigned nonzero=0;
    for (unsigned i=0;i<36;i++) {
        if (i==8 || i==13 || i==18 || i==23) { if (s[i]!='-') return 0; }
        else {
            if (!strchr("0123456789abcdef",s[i])) return 0;
            nonzero|=s[i]!='0';
        }
    }
    return nonzero!=0;
}
static int valid(const struct multios_shared_boot *r) {
    if (!uuid(r->boot_id) || !uuid(r->config_id) ||
        !memchr(r->profile_sha256,0,sizeof(r->profile_sha256)) || !hex(r->profile_sha256,64) ||
        !memchr(r->pool_name,0,sizeof(r->pool_name)) || strcmp(r->pool_name,"multios_pool") ||
        !memchr(r->thin_name,0,sizeof(r->thin_name)) ||
        !memchr(r->pool_uuid,0,sizeof(r->pool_uuid)) || !memchr(r->thin_uuid,0,sizeof(r->thin_uuid)) ||
        (r->selected_id!=1 && r->selected_id!=2) || r->peer_id!=3-r->selected_id ||
        !r->pool_bytes || r->pool_bytes%512 || !r->metadata_bytes || r->metadata_bytes%4096 ||
        r->metadata_bytes>(UINT64_C(16)<<30) ||
        r->chunk_sectors<128 || r->chunk_sectors>2097152 || r->chunk_sectors%128 ||
        r->pool_bytes%(r->chunk_sectors*512)) return -1;
    uint64_t devices[]={r->pool_dev,r->thin_dev,r->metadata_dev,r->data_dev};
    for (unsigned i=0;i<4;i++) {
        if (!devices[i]) return -1;
        for (unsigned j=0;j<i;j++) if (devices[i]==devices[j]) return -1;
    }
    const char *slot=r->selected_id==1 ? "a" : "b";
    char thin_name[32],prefix[64];
    snprintf(thin_name,sizeof(thin_name),"multios-data-%s",slot);
    snprintf(prefix,sizeof(prefix),"multios-%s-",r->config_id);
    size_t prefix_size=strlen(prefix);
    if (strcmp(r->thin_name,thin_name) || strlen(r->pool_uuid)!=prefix_size+32+5 ||
        strncmp(r->pool_uuid,prefix,prefix_size) || strcmp(r->pool_uuid+prefix_size+32,"-pool") ||
        strlen(r->thin_uuid)!=prefix_size+32+2 || strncmp(r->thin_uuid,r->pool_uuid,prefix_size+32) ||
        r->thin_uuid[prefix_size+32]!='-' || strcmp(r->thin_uuid+prefix_size+33,slot)) return -1;
    for (unsigned i=0;i<32;i++) if (!strchr("0123456789abcdef",r->pool_uuid[prefix_size+i])) return -1;
    uint64_t blocks=r->pool_bytes/(r->chunk_sectors*512);
    return r->selected_mapped_blocks_at_boot>blocks || r->peer_mapped_blocks>blocks-r->selected_mapped_blocks_at_boot ? -1 : 0;
}
static int matches(const struct multios_shared_boot *r,const struct multios_production_profile *p,const char *boot) {
    if (!p || !boot || valid(r) || !uuid(boot) || !uuid(p->transaction.config_id) ||
        !memchr(p->transaction.profile_sha256,0,sizeof(p->transaction.profile_sha256))) return -1;
    unsigned selected=p->transaction.operation==MULTIOS_TXN_ACTIVATE_A ? 1 :
        p->transaction.operation==MULTIOS_TXN_ACTIVATE_B ? 2 : 0;
    return !selected || p->thin.id_a!=selected || p->thin.id_b!=3-selected ||
        strcmp(r->boot_id,boot) || strcmp(r->config_id,p->transaction.config_id) ||
        strcmp(r->profile_sha256,p->transaction.profile_sha256) ||
        r->selected_id!=selected || r->peer_id!=p->thin.id_b ||
        r->pool_bytes!=p->thin.data_bytes || r->metadata_bytes!=p->thin.metadata_bytes ||
        r->chunk_sectors!=p->thin.chunk_sectors ||
        p->thin.sectors_a!=p->thin.data_bytes/512 || p->thin.sectors_b!=p->thin.sectors_a ? -1 : 0;
}
int multios_shared_boot_from_cold(const struct multios_production_profile *p,
    const struct multios_production_cold *c,const struct multios_disk_report *disk,
    const struct multios_existing_result *result,const char *boot,
    struct multios_shared_boot *out,char *why,size_t n) {
    if (!out) return fail(why,n,"cold receipt output required");
    memset(out,0,sizeof(*out));
    if (!p || !c || !disk || !result || !uuid(boot) || c->time || c->transaction ||
        !result->mappings_verified || result->last_step!=MULTIOS_TXN_VERIFIED ||
        c->selected_mapped_blocks>c->mapped_blocks || c->selected_mapping_records>c->mapping_records ||
        c->mapping_records>c->mapped_blocks || c->mapping_records>MULTIOS_PRODUCTION_MAPPING_RECORDS_MAX ||
        c->selected_mapping_records>c->selected_mapped_blocks ||
        (c->mapped_blocks && !c->mapping_records) ||
        (c->selected_mapped_blocks && !c->selected_mapping_records))
        return fail(why,n,"complete two-ID cold activation without history required");
    struct multios_shared_boot r={0};
    if (!memchr(p->transaction.config_id,0,sizeof(p->transaction.config_id)) ||
        !memchr(p->transaction.profile_sha256,0,sizeof(p->transaction.profile_sha256)) ||
        !memchr(result->objects[0].name,0,sizeof(result->objects[0].name)) ||
        !memchr(result->objects[1].name,0,sizeof(result->objects[1].name)) ||
        !memchr(result->objects[0].uuid,0,sizeof(result->objects[0].uuid)) ||
        !memchr(result->objects[1].uuid,0,sizeof(result->objects[1].uuid)))
        return fail(why,n,"bounded cold activation identity required");
    strcpy(r.boot_id,boot);strcpy(r.config_id,p->transaction.config_id);
    strcpy(r.profile_sha256,p->transaction.profile_sha256);
    strcpy(r.pool_name,result->objects[0].name);strcpy(r.thin_name,result->objects[1].name);
    strcpy(r.pool_uuid,result->objects[0].uuid);strcpy(r.thin_uuid,result->objects[1].uuid);
    r.pool_dev=result->objects[0].dev;r.thin_dev=result->objects[1].dev;
    r.metadata_dev=disk->role_devs[0];r.data_dev=disk->role_devs[1];
    r.pool_bytes=p->thin.data_bytes;r.metadata_bytes=p->thin.metadata_bytes;r.chunk_sectors=p->thin.chunk_sectors;
    r.selected_id=p->thin.id_a;r.peer_id=p->thin.id_b;
    r.selected_mapped_blocks_at_boot=c->selected_mapped_blocks;
    r.peer_mapped_blocks=c->mapped_blocks-c->selected_mapped_blocks;
    if (matches(&r,p,boot)) return fail(why,n,"cold receipt geometry/ID/DM identity differs");
    *out=r;return 0;
}
static int parent(int fd) {
    struct stat st;struct statfs fs;
    return fd<0 || fstat(fd,&st) || !S_ISDIR(st.st_mode) || st.st_uid || st.st_gid ||
        (st.st_mode&07777)!=0700 || fstatfs(fd,&fs) || (unsigned long)fs.f_type!=TMPFS_MAGIC ? -1 : 0;
}
static int encode(const struct multios_shared_boot *r,char *body,size_t n) {
    if (valid(r)) return -1;
    int got=snprintf(body,n,"schema=1\nboot_id=%s\nconfig_id=%s\nprofile_sha256=%s\n"
        "pool_name=%s\npool_uuid=%s\nthin_name=%s\nthin_uuid=%s\n"
        "pool_dev=%"PRIu64"\nthin_dev=%"PRIu64"\nmetadata_dev=%"PRIu64"\ndata_dev=%"PRIu64"\n"
        "pool_bytes=%"PRIu64"\nmetadata_bytes=%"PRIu64"\nchunk_sectors=%"PRIu64"\n"
        "selected_mapped_blocks_at_boot=%"PRIu64"\npeer_mapped_blocks=%"PRIu64"\nselected_id=%u\npeer_id=%u\n",
        r->boot_id,r->config_id,r->profile_sha256,r->pool_name,r->pool_uuid,r->thin_name,r->thin_uuid,
        r->pool_dev,r->thin_dev,r->metadata_dev,r->data_dev,r->pool_bytes,r->metadata_bytes,r->chunk_sectors,
        r->selected_mapped_blocks_at_boot,r->peer_mapped_blocks,r->selected_id,r->peer_id);
    return got<0 || (size_t)got>=n ? -1 : got;
}
int multios_shared_boot_publish_at(int dir,const struct multios_shared_boot *r,char *why,size_t n) {
    char body[BODY_MAX];int bytes=r ? encode(r,body,sizeof(body)) : -1;
    if (bytes<0 || parent(dir)) return fail(why,n,"valid cold receipt and private root tmpfs required");
    int fd=openat(dir,MULTIOS_SHARED_BOOT_FILE,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if (fd<0) return fail(why,n,"exclusive cold receipt unavailable; preserve existing file");
    int rc=-1;size_t done=0;
    while (done<(size_t)bytes) {
        ssize_t wrote=write(fd,body+done,(size_t)bytes-done);
        if (wrote<0 && errno==EINTR) continue;
        if (wrote<=0) goto end;
        done+=(size_t)wrote;
    }
    if (fsync(fd) || fchmod(fd,0444) || fsync(fd)) goto end;
    struct stat st,path;
    if (fstat(fd,&st) || st.st_uid || st.st_gid || st.st_nlink!=1 || !S_ISREG(st.st_mode) ||
        (st.st_mode&07777)!=0444 || st.st_size!=bytes ||
        fstatat(dir,MULTIOS_SHARED_BOOT_FILE,&path,AT_SYMLINK_NOFOLLOW) ||
        path.st_dev!=st.st_dev || path.st_ino!=st.st_ino || fsync(dir)) goto end;
    rc=0;
end:
    close(fd);
    return rc ? fail(why,n,"cold receipt incomplete; retain files and refuse readiness") : 0;
}
static int take(char **cursor,const char *key,char *out,size_t n) {
    size_t k=strlen(key);char *s=*cursor;
    if (strncmp(s,key,k) || s[k]!='=') return -1;
    s+=k+1;char *end=strchr(s,'\n');
    if (!end || end==s || (size_t)(end-s)>=n) return -1;
    memcpy(out,s,(size_t)(end-s));out[end-s]=0;*cursor=end+1;return 0;
}
static int integer(char **cursor,const char *key,uint64_t *out) {
    char value[21];
    if (take(cursor,key,value,sizeof(value)) || strspn(value,"0123456789")!=strlen(value) ||
        (value[0]=='0' && value[1])) return -1;
    errno=0;char *end;unsigned long long x=strtoull(value,&end,10);
    if (errno || *end) return -1;
    *out=x;return 0;
}
static int decode(char *body,struct multios_shared_boot *r) {
    char *s=body;uint64_t schema,selected,peer;
    if (integer(&s,"schema",&schema) || schema!=1) return -1;
#define TEXT(field) if (take(&s,#field,r->field,sizeof(r->field))) return -1
#define NUMBER(field) if (integer(&s,#field,&r->field)) return -1
    TEXT(boot_id);TEXT(config_id);TEXT(profile_sha256);TEXT(pool_name);TEXT(pool_uuid);TEXT(thin_name);TEXT(thin_uuid);
    NUMBER(pool_dev);NUMBER(thin_dev);NUMBER(metadata_dev);NUMBER(data_dev);NUMBER(pool_bytes);
    NUMBER(metadata_bytes);NUMBER(chunk_sectors);NUMBER(selected_mapped_blocks_at_boot);NUMBER(peer_mapped_blocks);
#undef TEXT
#undef NUMBER
    if (integer(&s,"selected_id",&selected) || integer(&s,"peer_id",&peer) || *s || selected>UINT32_MAX || peer>UINT32_MAX) return -1;
    r->selected_id=(uint32_t)selected;r->peer_id=(uint32_t)peer;return valid(r);
}
int multios_shared_boot_read_at(int dir,const struct multios_production_profile *p,
    const char *boot,struct multios_shared_boot *out,char *why,size_t n) {
    if (!out) return fail(why,n,"cold receipt output required");
    memset(out,0,sizeof(*out));
    if (parent(dir)) return fail(why,n,"private root tmpfs receipt directory required");
    int fd=openat(dir,MULTIOS_SHARED_BOOT_FILE,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if (fd<0) return fail(why,n,"cold receipt unavailable");
    struct stat st,after,path;char body[BODY_MAX],canonical[BODY_MAX];int rc=-1;
    struct multios_shared_boot r={0};struct statfs fs;
    if (fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_uid || st.st_gid || st.st_nlink!=1 ||
        (st.st_mode&07777)!=0444 || st.st_size<=0 || st.st_size>=(off_t)sizeof(body) ||
        fstatfs(fd,&fs) || (unsigned long)fs.f_type!=TMPFS_MAGIC) goto end;
    size_t done=0;
    while (done<(size_t)st.st_size) {
        ssize_t got=pread(fd,body+done,(size_t)st.st_size-done,(off_t)done);
        if (got<0 && errno==EINTR) continue;
        if (got<=0) goto end;
        done+=(size_t)got;
    }
    if (memchr(body,0,done)) goto end;
    body[done]=0;
    if (decode(body,&r) || matches(&r,p,boot) || encode(&r,canonical,sizeof(canonical))!=(int)done ||
        memcmp(body,canonical,done) || fstat(fd,&after) || after.st_dev!=st.st_dev || after.st_ino!=st.st_ino ||
        after.st_size!=st.st_size || after.st_mode!=st.st_mode || after.st_uid || after.st_gid || after.st_nlink!=1 ||
        after.st_mtim.tv_sec!=st.st_mtim.tv_sec || after.st_mtim.tv_nsec!=st.st_mtim.tv_nsec ||
        after.st_ctim.tv_sec!=st.st_ctim.tv_sec || after.st_ctim.tv_nsec!=st.st_ctim.tv_nsec ||
        fstatat(dir,MULTIOS_SHARED_BOOT_FILE,&path,AT_SYMLINK_NOFOLLOW) ||
        path.st_dev!=st.st_dev || path.st_ino!=st.st_ino) goto end;
    *out=r;rc=0;
end:
    close(fd);
    return rc ? fail(why,n,"cold receipt invalid, changed or from another boot/profile") : 0;
}
int multios_shared_current_boot(char out[37],char *why,size_t n) {
    memset(out,0,37);
    int fd=open("/proc/sys/kernel/random/boot_id",O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    if (fd<0) return fail(why,n,"kernel boot identity unavailable");
    char body[38];struct statfs fs;struct stat st;
    ssize_t got;do { got=pread(fd,body,sizeof(body),0); } while (got<0 && errno==EINTR);
    int rc=fstatfs(fd,&fs) || (unsigned long)fs.f_type!=PROC_SUPER_MAGIC ||
        fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_uid || (st.st_mode&0222) || got!=37 || body[36]!='\n';
    close(fd);body[36]=0;
    if (rc || !uuid(body)) return fail(why,n,"kernel boot identity differs");
    memcpy(out,body,37);return 0;
}
int multios_shared_boot_publish(const struct multios_production_profile *p,
    const struct multios_production_cold *c,const struct multios_disk_report *disk,
    const struct multios_existing_result *result,char *why,size_t n) {
    char boot[37];struct multios_shared_boot r;
    if (multios_shared_current_boot(boot,why,n) ||
        multios_shared_boot_from_cold(p,c,disk,result,boot,&r,why,n)) return -1;
    int dev=open("/dev",O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);
    struct stat st;struct statfs fs;
    if (dev<0 || fstat(dev,&st) || !S_ISDIR(st.st_mode) || st.st_uid || st.st_gid ||
        (st.st_mode&0022) || fstatfs(dev,&fs) || (unsigned long)fs.f_type!=TMPFS_MAGIC ||
        (mkdirat(dev,MULTIOS_SHARED_BOOT_DIRECTORY,0700) && errno!=EEXIST)) {
        if (dev>=0) close(dev);
        return fail(why,n,"root tmpfs capacity publication parent unavailable");
    }
    int dir=openat(dev,MULTIOS_SHARED_BOOT_DIRECTORY,O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);
    close(dev);int rc=multios_shared_boot_publish_at(dir,&r,why,n);
    if (dir>=0) close(dir);
    return rc;
}
