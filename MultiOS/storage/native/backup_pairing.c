/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Revocable current pairing; existing backup version publication stays separate.
 * Reuses the activation transaction's SHA and fsync/anchored-FD conventions. */
#define _GNU_SOURCE
#include "backup_pairing.h"
#include "txn_hash.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>

#define SEAL "current.seal"
#define PENDING "pairing.pending"
#define LOCK "pairing.lock"
#define BYTES 288u
struct multios_backup_pairing {
    int dir,lock,poison,revoked,fixture,has_capture;
    uid_t uid;pid_t pid;struct stat directory,lock_stat;
    uint64_t device;struct multios_backup_pairing_expected expected;
    unsigned char capture_bytes[BYTES];struct multios_backup_pairing_record capture;
};
static int fail(char *why,size_t n,const char *s) { if (why && n) snprintf(why,n,"%s",s);return -1; }
static int nonzero(const unsigned char *p,size_t n) { while (n--) if (*p++) return 1;return 0; }
static int hex(const char *p,size_t n) {
    int nz=0;
    for (size_t i=0;i<n;i++) { if (!((p[i]>='0' && p[i]<='9') || (p[i]>='a' && p[i]<='f'))) return 0;nz|=p[i]!='0'; }
    return nz;
}
static int uuid(const char *p) {
    if (strnlen(p,37)!=36) return 0;
    char raw[32];unsigned used=0;
    for (unsigned i=0;i<36;i++) {
        if (i==8 || i==13 || i==18 || i==23) { if (p[i]!='-') return 0; }
        else raw[used++]=p[i];
    }
    return hex(raw,sizeof(raw));
}
static int digest(const char *p) { return p && strnlen(p,65)==64 && hex(p,64); }
static int version(const char *p) { return p && strnlen(p,35)==34 && !memcmp(p,"v-",2) && hex(p+2,32); }
static int same(const struct stat *a,const struct stat *b) { return a->st_dev==b->st_dev && a->st_ino==b->st_ino; }
static void p64(unsigned char *p,uint64_t x) { for (unsigned i=0;i<8;i++) p[i]=(unsigned char)(x>>(8*i)); }
static uint64_t u64(const unsigned char *p) { uint64_t x=0;for (unsigned i=0;i<8;i++) x|=(uint64_t)p[i]<<(8*i);return x; }
static int metadata_size(uint64_t n) { return n>=UINT64_C(4194304) && n<=UINT64_C(16)*1024*1024*1024 && !(n%4096); }
static void to_hex(const unsigned char *in,size_t n,char *out) {
    static const char chars[]="0123456789abcdef";
    for (size_t i=0;i<n;i++) { out[2*i]=chars[in[i]>>4];out[2*i+1]=chars[in[i]&15]; }out[2*n]=0;
}
static unsigned nibble(char c) { return (unsigned)(c<='9' ? c-'0' : c-'a'+10); }
static void from_hex(const char *in,unsigned char *out,size_t n) { for (size_t i=0;i<n;i++) out[i]=(unsigned char)(nibble(in[2*i])*16+nibble(in[2*i+1])); }
static int absent(int dir,const char *name) {
    struct stat s;return fstatat(dir,name,&s,AT_SYMLINK_NOFOLLOW)<0 && errno==ENOENT ? 0 : -1;
}
static int regular(struct multios_backup_pairing *c,int fd,const char *name,off_t size,struct stat *out) {
    struct stat entry;
    return fstat(fd,out) || !S_ISREG(out->st_mode) || out->st_uid!=c->uid ||
        (out->st_mode&07777)!=0600 || out->st_nlink!=1 || out->st_size!=size ||
        fstatat(c->dir,name,&entry,AT_SYMLINK_NOFOLLOW) || !same(out,&entry) ? -1 : 0;
}
static int directory(struct multios_backup_pairing *c) {
    struct stat s;struct statfs fs;int flags=fcntl(c->dir,F_GETFL);
    return flags<0 || (flags&O_PATH) || (flags&O_ACCMODE)!=O_RDONLY || fstat(c->dir,&s) ||
        !S_ISDIR(s.st_mode) || s.st_uid!=c->uid || (s.st_mode&07777)!=0700 || !s.st_nlink ||
        !same(&s,&c->directory) || (!c->fixture && ((uint64_t)s.st_dev!=c->device ||
        fstatfs(c->dir,&fs) || (unsigned long)fs.f_type!=EXT4_SUPER_MAGIC)) ? -1 : 0;
}
static int anchors(struct multios_backup_pairing *c,char *why,size_t n) {
    struct stat s;
    if (!c || !why || !n || c->pid!=getpid() || c->uid!=geteuid()) return fail(why,n,"pairing context process/owner differs");
    if (c->poison) return fail(why,n,"pairing mutation uncertain; close and preserve evidence");
    if (directory(c) || regular(c,c->lock,LOCK,0,&s) || !same(&s,&c->lock_stat) || absent(c->dir,PENDING)) {
        c->poison=1;return fail(why,n,"pairing directory/lock changed or pending evidence requires reconciliation");
    }
    return 0;
}
static int read_all(int fd,unsigned char *p,size_t n) {
    size_t at=0;while (at<n) {
        ssize_t got=pread(fd,p+at,n-at,(off_t)at);
        if (got<0 && errno==EINTR) continue;
        if (got<=0) return -1;
        at+=(size_t)got;
    }return 0;
}
static int write_all(int fd,const unsigned char *p,size_t n) {
    while (n) { ssize_t got=write(fd,p,n);if (got<0 && errno==EINTR) continue;if (got<=0) return -1;p+=got;n-=(size_t)got; }return 0;
}
static void capture_proof(const unsigned char b[BYTES],char out[65]) {
    unsigned char content[256],sum[32];memcpy(content,b,sizeof(content));memset(content+152,0,34);
    multios_txn_sha256(content,sizeof(content),sum);to_hex(sum,sizeof(sum),out);
}
static int parse(struct multios_backup_pairing *c,const unsigned char b[BYTES],struct multios_backup_pairing_record *r) {
    unsigned char sum[32];char epoch[37]={0},v[35]={0};memcpy(epoch,b+116,36);memcpy(v,b+152,34);
    multios_txn_sha256(b,256,sum);
    if (memcmp(b,"MOSPAIR2",8) || b[8]!=2 || nonzero(b+9,3) || b[12]!=32 || b[13]!=1 || nonzero(b+14,2) ||
        memcmp(b+16,c->expected.config_id,36) || memcmp(b+52,c->expected.profile_sha256,64) ||
        !uuid(epoch) || !version(v) || nonzero(b+186,6) || !metadata_size(u64(b+192)) ||
        !nonzero(b+200,32) || nonzero(b+232,24) || memcmp(b+256,sum,32)) return -1;
    memset(r,0,sizeof(*r));memcpy(r->epoch,epoch,sizeof(epoch));memcpy(r->version,v,sizeof(v));
    r->metadata_bytes=u64(b+192);to_hex(b+200,32,r->metadata_sha256);capture_proof(b,r->proof_sha256);return 0;
}
/* Parse the anchored record; no global state is inferred from a missing file. */
static int load(struct multios_backup_pairing *c,struct multios_backup_pairing_record *r,int *clean) {
    *clean=0;memset(r,0,sizeof(*r));
    int fd=openat(c->dir,SEAL,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if (fd<0) return errno==ENOENT ? 0 : -1;
    struct stat a,b;unsigned char body[BYTES];int rc=-1;
    if (regular(c,fd,SEAL,BYTES,&a) || read_all(fd,body,sizeof(body)) || parse(c,body,r) ||
        regular(c,fd,SEAL,BYTES,&b) || !same(&a,&b) ||
        a.st_mtim.tv_sec!=b.st_mtim.tv_sec || a.st_mtim.tv_nsec!=b.st_mtim.tv_nsec ||
        a.st_ctim.tv_sec!=b.st_ctim.tv_sec || a.st_ctim.tv_nsec!=b.st_ctim.tv_nsec) goto done;
    *clean=1;rc=0;
done:close(fd);return rc;
}
void multios_backup_pairing_close(struct multios_backup_pairing *c) {
    if (!c) return;
    if (c->lock>=0) close(c->lock);
    if (c->dir>=0) close(c->dir);
    free(c);
}
static int open_pairing(int parent,uint64_t device,const struct multios_backup_pairing_expected *e,
    struct multios_backup_pairing **out,char *why,size_t n,int fixture) {
    if (out) *out=NULL;
    if (!out || !why || !n || !e || !uuid(e->config_id) || !digest(e->profile_sha256) ||
        (!fixture && (getuid() || geteuid() || !device))) return fail(why,n,"trusted deployment/root Backup context required");
    struct multios_backup_pairing *c=calloc(1,sizeof(*c));if (!c) return fail(why,n,"pairing context allocation failed");
    c->dir=c->lock=-1;c->uid=geteuid();c->pid=getpid();c->device=device;c->fixture=fixture;c->expected=*e;
    c->dir=fcntl(parent,F_DUPFD_CLOEXEC,3);int rc=-1,fresh=0;
    if (c->dir<0 || fstat(c->dir,&c->directory) || directory(c) || absent(c->dir,PENDING)) goto done;
    c->lock=openat(c->dir,LOCK,O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK,0600);
    if (c->lock>=0) fresh=1;
    else if (errno==EEXIST) c->lock=openat(c->dir,LOCK,O_RDWR|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if (c->lock<0 || regular(c,c->lock,LOCK,0,&c->lock_stat) || flock(c->lock,LOCK_EX|LOCK_NB) ||
        (fresh && (fsync(c->lock) || fsync(c->dir))) || anchors(c,why,n)) goto done;
    struct multios_backup_pairing_record r;int clean;
    if (load(c,&r,&clean)) goto done;
    *out=c;rc=0;
done:if (rc) { multios_backup_pairing_close(c);fail(why,n,"private independent Backup directory/lock/seal unavailable; preserve evidence"); }return rc;
}
int multios_backup_pairing_open_at(int parent,uint64_t device,const struct multios_backup_pairing_expected *e,
    struct multios_backup_pairing **out,char *why,size_t n) { return open_pairing(parent,device,e,out,why,n,0); }
#ifdef MULTIOS_PAIRING_HOST_FIXTURE
int multios_backup_pairing_open_fixture(int parent,const struct multios_backup_pairing_expected *e,
    struct multios_backup_pairing **out,char *why,size_t n) { return open_pairing(parent,0,e,out,why,n,1); }
#endif
int multios_backup_pairing_read(struct multios_backup_pairing *c,struct multios_backup_pairing_record *r,int *clean,char *why,size_t n) {
    if (r) memset(r,0,sizeof(*r));
    if (clean) *clean=0;
    if (!r || !clean || anchors(c,why,n)) return -1;
    if (load(c,r,clean)) { c->poison=1;*clean=0;return fail(why,n,"current pairing record differs; preserve evidence"); }
    /* Reconcile a complete named seal whose prior parent fsync was uncertain.
     * Pending evidence is never reconciled implicitly. No writes were allowed
     * by a failed publisher; the trusted capture obligations still apply. */
    if (*clean && fsync(c->dir)) { *clean=0;return fail(why,n,"current pairing naming durability unconfirmed"); }
    return 0;
}
int multios_backup_pairing_revoke(struct multios_backup_pairing *c,char *why,size_t n) {
    if (anchors(c,why,n)) return -1;
    struct multios_backup_pairing_record r;int clean;
    if (load(c,&r,&clean) || (clean && unlinkat(c->dir,SEAL,0)) || fsync(c->dir) || absent(c->dir,SEAL)) {
        c->poison=1;return fail(why,n,"pairing revocation NOT durable; no writable operation permitted");
    }
    c->revoked=1;c->has_capture=0;memset(&c->capture,0,sizeof(c->capture));
    memset(c->capture_bytes,0,sizeof(c->capture_bytes));
    snprintf(why,n,"current pairing durably absent; caller still owes physical/maintenance authorization");return 0;
}
int multios_backup_pairing_prepare(struct multios_backup_pairing *c,uint64_t bytes,const char *hash,
    struct multios_backup_pairing_record *out,char *why,size_t n) {
    if (out) memset(out,0,sizeof(*out));
    if (!out || anchors(c,why,n)) return -1;
    if (!c->revoked || c->has_capture || !metadata_size(bytes) || !digest(hash) || absent(c->dir,SEAL))
        return fail(why,n,"durably revoked context and authenticated fresh cold capture required");
    unsigned char b[BYTES]={0},random[16];size_t used=0;
    while (used<sizeof(random)) {
        ssize_t got=getrandom(random+used,sizeof(random)-used,GRND_NONBLOCK);
        if (got<0 && errno==EINTR) continue;
        if (got<=0) return fail(why,n,"fresh pairing epoch unavailable");
        used+=(size_t)got;
    }
    random[6]=(unsigned char)((random[6]&15)|64);random[8]=(unsigned char)((random[8]&63)|128);
    char raw[33],epoch[37];to_hex(random,sizeof(random),raw);
    snprintf(epoch,sizeof(epoch),"%.8s-%.4s-%.4s-%.4s-%.12s",raw,raw+8,raw+12,raw+16,raw+20);
    memcpy(b,"MOSPAIR2",8);b[8]=2;b[12]=32;b[13]=1;memcpy(b+16,c->expected.config_id,36);
    memcpy(b+52,c->expected.profile_sha256,64);memcpy(b+116,epoch,36);
    p64(b+192,bytes);from_hex(hash,b+200,32);
    memcpy(out->epoch,epoch,sizeof(epoch));out->metadata_bytes=bytes;
    memcpy(out->metadata_sha256,hash,64);capture_proof(b,out->proof_sha256);
    c->capture=*out;memcpy(c->capture_bytes,b,sizeof(b));c->has_capture=1;
    snprintf(why,n,"capture prepared in memory only; publish version before sealing current pairing");return 0;
}
int multios_backup_pairing_publish(struct multios_backup_pairing *c,const char *v,const struct multios_backup_pairing_record *capture,
    struct multios_backup_pairing_record *out,char *why,size_t n) {
    struct multios_backup_pairing_record token;if (capture) token=*capture;
    if (out) memset(out,0,sizeof(*out));
    if (!out || !capture || anchors(c,why,n)) return -1;
    if (!c->revoked || !c->has_capture || !version(v) || absent(c->dir,SEAL) ||
        nonzero((const unsigned char *)token.version,sizeof(token.version)) || token.metadata_bytes!=c->capture.metadata_bytes ||
        memcmp(token.epoch,c->capture.epoch,sizeof(token.epoch)) ||
        memcmp(token.metadata_sha256,c->capture.metadata_sha256,sizeof(token.metadata_sha256)) ||
        memcmp(token.proof_sha256,c->capture.proof_sha256,sizeof(token.proof_sha256)))
        return fail(why,n,"exact prepared capture and authenticated published version required");
    unsigned char b[BYTES];memcpy(b,c->capture_bytes,sizeof(b));memcpy(b+152,v,34);multios_txn_sha256(b,256,b+256);
    int fd=openat(c->dir,PENDING,O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK,0600);
    int check=-1,rc=-1;struct stat st;unsigned char readback[BYTES];
    if (fd<0 || regular(c,fd,PENDING,0,&st) || write_all(fd,b,sizeof(b)) || fsync(fd)) goto done;
    check=openat(c->dir,PENDING,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if (check<0 || regular(c,check,PENDING,BYTES,&st) || read_all(check,readback,sizeof(readback)) ||
        memcmp(readback,b,sizeof(b)) || parse(c,readback,out) ||
        linkat(c->dir,PENDING,c->dir,SEAL,0) || unlinkat(c->dir,PENDING,0) || fsync(c->dir) ||
        regular(c,check,SEAL,BYTES,&st)) goto done;
    c->revoked=0;c->has_capture=0;snprintf(why,n,"current cold pairing named and synced; no restore/device write authority");rc=0;
done:
    if (check>=0) close(check);
    if (fd>=0) close(fd);
    if (rc) { c->poison=1;memset(out,0,sizeof(*out));fail(why,n,"pairing publication uncertain; preserve files, grant no authority"); }
    return rc;
}
