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
#include "activation_txn.h"
#include "txn_hash.h"
#include <dirent.h>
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

#define HEADER 256u
#define RECORD 64u
#define COMMIT 128u
#define MAX_BYTES (HEADER+16u*RECORD)
#define DIR_NAME "multios-txn"
#define LOCK_NAME "control.lock"
#define JOURNAL "activation.journal"
#define TAIL "commit.tail"
#define NEXT "commit.next"
struct multios_txn {
    int parent,dir,lock,journal,tail,poison,reopened;
    uid_t uid;pid_t pid;struct stat directory,lock_stat,journal_stat,tail_stat;
    struct multios_txn_expected expected;
    unsigned char header[HEADER];uint64_t seq;
};
static int fail(char *why,size_t size,const char *message) { if (why && size) snprintf(why,size,"%s",message);return -1; }
static uint32_t u32(const unsigned char *p) { return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24; }
static uint64_t u64(const unsigned char *p) { return u32(p)|(uint64_t)u32(p+4)<<32; }
static void p32(unsigned char *p,uint32_t v) { for (unsigned i=0;i<4;i++) p[i]=(unsigned char)(v>>(8*i)); }
static void p64(unsigned char *p,uint64_t v) { for (unsigned i=0;i<8;i++) p[i]=(unsigned char)(v>>(8*i)); }
static int zeros(const unsigned char *p,size_t n) { for (size_t i=0;i<n;i++) if (p[i]) return 0;return 1; }
static uint32_t crc(const unsigned char *p,size_t n) {
    uint32_t v=0xffffffff;
    for (size_t i=0;i<n;i++) { v^=p[i];for (unsigned j=0;j<8;j++) v=(v>>1)^(0xedb88320u&((uint32_t)0-(v&1u))); }
    return ~v;
}
static int hex_text(const char *s,size_t n) {
    int nonzero=0;
    for (size_t i=0;i<n;i++) { if (!((s[i]>='0' && s[i]<='9') || (s[i]>='a' && s[i]<='f'))) return 0;if (s[i]!='0') nonzero=1; }
    return nonzero;
}
static int uuid(const char *s) {
    if (strnlen(s,37)!=36) return 0;
    int nonzero=0;
    for (unsigned i=0;i<36;i++) {
        if (i==8 || i==13 || i==18 || i==23) { if (s[i]!='-') return 0; }
        else { if (!((s[i]>='0' && s[i]<='9') || (s[i]>='a' && s[i]<='f'))) return 0;if (s[i]!='0') nonzero=1; }
    }
    return nonzero;
}
static int expected_ok(const struct multios_txn_expected *e) {
    return e && (e->operation==MULTIOS_TXN_ACTIVATE_A || e->operation==MULTIOS_TXN_ACTIVATE_B) && uuid(e->config_id) &&
        strnlen(e->profile_sha256,65)==64 && hex_text(e->profile_sha256,64);
}
static int boot_id(char out[37]) {
    int fd=open("/proc/sys/kernel/random/boot_id",O_RDONLY|O_CLOEXEC|O_NOFOLLOW);struct statfs fs;char b[64];
    if (fd<0) return -1;
    if (fstatfs(fd,&fs) || (unsigned long)fs.f_type!=PROC_SUPER_MAGIC) { close(fd);return -1; }
    ssize_t n;do { n=read(fd,b,sizeof(b)); } while (n<0 && errno==EINTR);close(fd);
    if (n!=37 || b[36]!='\n') return -1;
    memcpy(out,b,36);out[36]=0;return uuid(out) ? 0 : -1;
}
static int same_inode(const struct stat *a,const struct stat *b) { return a->st_dev==b->st_dev && a->st_ino==b->st_ino; }
static int regular(struct multios_txn *c,int fd,const char *name,struct stat *st) {
    struct stat path;
    return fstat(fd,st) || !S_ISREG(st->st_mode) || st->st_uid!=c->uid || (st->st_mode&07777)!=0600 || st->st_nlink!=1 ||
        fstatat(c->dir,name,&path,AT_SYMLINK_NOFOLLOW) || !same_inode(st,&path) ? -1 : 0;
}
static int scan(struct multios_txn *c,int allow_next) {
    int fd=fcntl(c->dir,F_DUPFD_CLOEXEC,3);if (fd<0) return -1;DIR *d=fdopendir(fd);if (!d) { close(fd);return -1; }
    rewinddir(d);int rc=0;struct dirent *entry;
    for (;;) {
        errno=0;entry=readdir(d);if (!entry) { if (errno) rc=-1;break; }
        const char *s=entry->d_name;
        if (!strcmp(s,".") || !strcmp(s,"..") || !strcmp(s,LOCK_NAME) || !strcmp(s,JOURNAL) || !strcmp(s,TAIL) || (allow_next && !strcmp(s,NEXT))) continue;
        rc=-1;break;
    }
    closedir(d);return rc;
}
static int anchors(struct multios_txn *c) {
    struct stat parent,dir,path,lock,journal,tail;
    if (fstat(c->parent,&parent) || !S_ISDIR(parent.st_mode) || parent.st_uid!=c->uid || (parent.st_mode&0022) ||
        fstat(c->dir,&dir) || !S_ISDIR(dir.st_mode) || dir.st_uid!=c->uid || (dir.st_mode&07777)!=0700 || !dir.st_nlink ||
        !same_inode(&dir,&c->directory) || fstatat(c->parent,DIR_NAME,&path,AT_SYMLINK_NOFOLLOW) || !same_inode(&dir,&path) || scan(c,0) ||
        regular(c,c->lock,LOCK_NAME,&lock) || lock.st_size || !same_inode(&lock,&c->lock_stat) ||
        regular(c,c->journal,JOURNAL,&journal) || !same_inode(&journal,&c->journal_stat) ||
        regular(c,c->tail,TAIL,&tail) || tail.st_size!=COMMIT || !same_inode(&tail,&c->tail_stat)) return -1;
    return 0;
}
static int read_all(int fd,void *out,size_t n) {
    size_t used=0;
    while (used<n) { ssize_t got=pread(fd,(unsigned char *)out+used,n-used,(off_t)used);if (got<0 && errno==EINTR) continue;if (got<=0) return -1;used+=(size_t)got; }
    return 0;
}
static int write_all(int fd,const unsigned char *p,size_t n) {
    while (n) { ssize_t got=write(fd,p,n);if (got<0 && errno==EINTR) continue;if (got<=0) return -1;p+=got;n-=(size_t)got; }
    return 0;
}
static int transition(struct multios_txn_status *s,const struct multios_txn_event *e) {
    if (!e || s->step==MULTIOS_TXN_VERIFIED || s->step==MULTIOS_TXN_ABORT ||
        (e->step!=MULTIOS_TXN_ABORT && e->step!=s->step+1) || e->step<1 || e->step>MULTIOS_TXN_ABORT) return -1;
    unsigned role=(e->step==1 || e->step>=14) ? 0 : e->step<8 ? 1 : 2;
    if (e->role!=role || (e->step==15 ? !e->error : e->error!=0)) return -1;
    if (!role) { if (e->dev || e->event_nr) return -1; }
    else if (e->step==2 || e->step==8) {
        if (e->dev || e->event_nr) return -1;
        s->intent_mask|=1u<<(role-1);
    } else if (e->step==3 || e->step==9) {
        if (!e->dev || !(s->intent_mask&(1u<<(role-1))) || (role==2 && e->dev==s->created_dev[0])) return -1;
        s->created_dev[role-1]=e->dev;s->ack_mask|=1u<<(role-1);
    } else if (!e->dev || e->dev!=s->created_dev[role-1]) return -1;
    s->step=e->step;s->seq++;s->next_step=e->step>=14 ? 0 : e->step+1;s->startup_ready=0;return 0;
}
static int parse(struct multios_txn *c,const unsigned char *b,size_t n,struct multios_txn_status *s) {
    if (n<HEADER || n>MAX_BYTES || (n-HEADER)%RECORD || memcmp(b,c->header,HEADER)) return -1;
    memset(s,0,sizeof(*s));s->next_step=1;s->reopened=(uint32_t)c->reopened;
    for (size_t off=HEADER;off<n;off+=RECORD) {
        const unsigned char *r=b+off;
        if (memcmp(r,"TXE1",4) || u32(r+4)!=RECORD || u64(r+8)!=s->seq+1 || !zeros(r+40,20) || u32(r+60)!=crc(r,60)) return -1;
        struct multios_txn_event e={.step=u32(r+16),.role=u32(r+20),.dev=u64(r+24),.event_nr=u32(r+32),.error=u32(r+36)};
        if (transition(s,&e)) return -1;
    }
    return 0;
}
static int tail_valid(struct multios_txn *c,const unsigned char *journal,size_t n,const struct multios_txn_status *s) {
    unsigned char t[COMMIT],digest[32];multios_txn_sha256(journal,n,digest);
    if (read_all(c->tail,t,sizeof(t)) || memcmp(t,"MTCOM024",8) || u32(t+8)!=1 || u32(t+12)!=COMMIT ||
        u64(t+16)!=s->seq || u64(t+24)!=n || memcmp(t+32,digest,32) || memcmp(t+64,c->header+188,16) ||
        u64(t+80)!=(uint64_t)c->journal_stat.st_dev || u64(t+88)!=(uint64_t)c->journal_stat.st_ino ||
        u64(t+96)!=(uint64_t)c->tail_stat.st_dev || u64(t+104)!=(uint64_t)c->tail_stat.st_ino ||
        !zeros(t+112,12) || u32(t+124)!=crc(t,124)) return -1;
    return 0;
}
static int verify(struct multios_txn *c,struct multios_txn_status *s) {
    struct stat st;
    if (anchors(c) || fstat(c->journal,&st) || st.st_size<HEADER || st.st_size>MAX_BYTES) return -1;
    unsigned char b[MAX_BYTES];size_t n=(size_t)st.st_size;
    return read_all(c->journal,b,n) || parse(c,b,n,s) || s->seq!=c->seq || tail_valid(c,b,n,s) ? -1 : 0;
}
static int context(struct multios_txn *c,struct multios_txn_status *s,char *why,size_t n) {
    if (!c || !s || !why || !n || c->pid!=getpid() || c->uid!=geteuid()) return fail(why,n,"context owner process differs");
    if (c->poison) return fail(why,n,"transaction integrity already failed");
    if (verify(c,s)) { c->poison=1;return fail(why,n,"runtime identity or committed journal mismatch"); }
    return 0;
}
static int commit_tail(struct multios_txn *c,const unsigned char *journal,size_t n,uint64_t seq) {
    int fd=openat(c->dir,NEXT,O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK,0600);struct stat st;
    if (fd<0) return -1;
    int rc=-1;unsigned char t[COMMIT]={0};
    if (regular(c,fd,NEXT,&st) || st.st_size) goto done;
    memcpy(t,"MTCOM024",8);p32(t+8,1);p32(t+12,COMMIT);p64(t+16,seq);p64(t+24,n);multios_txn_sha256(journal,n,t+32);
    memcpy(t+64,c->header+188,16);p64(t+80,(uint64_t)c->journal_stat.st_dev);p64(t+88,(uint64_t)c->journal_stat.st_ino);
    p64(t+96,(uint64_t)st.st_dev);p64(t+104,(uint64_t)st.st_ino);p32(t+124,crc(t,124));
    if (write_all(fd,t,sizeof(t)) || fsync(fd) || renameat(c->dir,NEXT,c->dir,TAIL) || fsync(c->dir)) goto done;
    if (c->tail>=0) close(c->tail);
    c->tail=fd;c->tail_stat=st;fd=-1;rc=0;
done:if (fd>=0) close(fd);return rc;
}
static int header_valid(struct multios_txn *c) {
    const unsigned char *h=c->header;char boot[37];
    return memcmp(h,"MOTXN024",8) || u32(h+8)!=1 || u32(h+12)!=HEADER || boot_id(boot) || memcmp(h+16,boot,36) ||
        memcmp(h+52,c->expected.config_id,36) || memcmp(h+88,c->expected.profile_sha256,64) || u32(h+152)!=c->expected.operation ||
        u64(h+156)!=(uint64_t)c->lock_stat.st_dev || u64(h+164)!=(uint64_t)c->lock_stat.st_ino ||
        u64(h+172)!=(uint64_t)c->journal_stat.st_dev || u64(h+180)!=(uint64_t)c->journal_stat.st_ino || zeros(h+188,16) ||
        u64(h+204)!=(uint64_t)c->directory.st_dev || u64(h+212)!=(uint64_t)c->directory.st_ino ||
        !zeros(h+220,32) || u32(h+252)!=crc(h,252) ? -1 : 0;
}
void multios_txn_close(struct multios_txn *c) {
    if (!c) return;
    if (c->tail>=0) close(c->tail);
    if (c->journal>=0) close(c->journal);
    if (c->dir>=0) close(c->dir);
    if (c->parent>=0) close(c->parent);
    if (c->lock>=0) close(c->lock);
    free(c);
}
static int acquire_at(int parent,const struct multios_txn_expected *e,struct multios_txn **out,char *why,size_t n,int fixture) {
    if (out) *out=NULL;
    if (!out || !why || !n || !expected_ok(e) || (!fixture && geteuid())) return fail(why,n,"valid ACTIVATE_A identity and root context required");
    struct multios_txn *c=calloc(1,sizeof(*c));if (!c) return fail(why,n,"transaction allocation failed");
    c->parent=c->dir=c->lock=c->journal=c->tail=-1;c->uid=geteuid();c->pid=getpid();c->expected=*e;
    c->parent=fcntl(parent,F_DUPFD_CLOEXEC,3);struct stat p;struct statfs fs;int rc=-1;
    if (c->parent<0 || fstat(c->parent,&p) || !S_ISDIR(p.st_mode) || p.st_uid!=c->uid || (p.st_mode&0022) ||
        fstatfs(c->parent,&fs) || (!fixture && (unsigned long)fs.f_type!=TMPFS_MAGIC)) goto done;
    if (mkdirat(c->parent,DIR_NAME,0700) && errno!=EEXIST) goto done;
    c->dir=openat(c->parent,DIR_NAME,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    if (c->dir<0 || fstat(c->dir,&c->directory) || c->directory.st_uid!=c->uid || (c->directory.st_mode&07777)!=0700 ||
        fstatfs(c->dir,&fs) || (!fixture && (unsigned long)fs.f_type!=TMPFS_MAGIC) || scan(c,1)) goto done;
    int fresh=0;c->lock=openat(c->dir,LOCK_NAME,O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK,0600);
    if (c->lock>=0) fresh=1;else if (errno==EEXIST) c->lock=openat(c->dir,LOCK_NAME,O_RDWR|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if (c->lock<0 || regular(c,c->lock,LOCK_NAME,&c->lock_stat) || c->lock_stat.st_size || flock(c->lock,LOCK_EX|LOCK_NB) || scan(c,0)) goto done;
    if (fresh) {
        struct stat unexpected;char boot[37];
        if (!fstatat(c->dir,JOURNAL,&unexpected,AT_SYMLINK_NOFOLLOW) || errno!=ENOENT ||
            !fstatat(c->dir,TAIL,&unexpected,AT_SYMLINK_NOFOLLOW) || errno!=ENOENT || boot_id(boot)) goto done;
        c->journal=openat(c->dir,JOURNAL,O_RDWR|O_APPEND|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK,0600);
        if (c->journal<0 || regular(c,c->journal,JOURNAL,&c->journal_stat) || c->journal_stat.st_size) goto done;
        unsigned char *h=c->header;memcpy(h,"MOTXN024",8);p32(h+8,1);p32(h+12,HEADER);memcpy(h+16,boot,36);
        memcpy(h+52,e->config_id,36);memcpy(h+88,e->profile_sha256,64);p32(h+152,e->operation);
        p64(h+156,(uint64_t)c->lock_stat.st_dev);p64(h+164,(uint64_t)c->lock_stat.st_ino);
        p64(h+172,(uint64_t)c->journal_stat.st_dev);p64(h+180,(uint64_t)c->journal_stat.st_ino);
        size_t used=0;while (used<16) { ssize_t got=getrandom(h+188+used,16-used,GRND_NONBLOCK);if (got<0 && errno==EINTR) continue;if (got<=0) goto done;used+=(size_t)got; }
        p64(h+204,(uint64_t)c->directory.st_dev);p64(h+212,(uint64_t)c->directory.st_ino);p32(h+252,crc(h,252));
        if (zeros(h+188,16) || write_all(c->journal,h,HEADER) || fsync(c->journal) || fsync(c->lock) || fsync(c->dir) ||
            fsync(c->parent) || commit_tail(c,h,HEADER,0)) goto done;
    } else {
        c->reopened=1;c->journal=openat(c->dir,JOURNAL,O_RDWR|O_APPEND|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
        c->tail=openat(c->dir,TAIL,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
        if (c->journal<0 || c->tail<0 || regular(c,c->journal,JOURNAL,&c->journal_stat) || regular(c,c->tail,TAIL,&c->tail_stat) ||
            c->tail_stat.st_size!=COMMIT || read_all(c->journal,c->header,HEADER) || header_valid(c)) goto done;
        if (c->journal_stat.st_size<HEADER || c->journal_stat.st_size>MAX_BYTES) goto done;
        unsigned char b[MAX_BYTES];struct multios_txn_status status;
        if (read_all(c->journal,b,(size_t)c->journal_stat.st_size) || parse(c,b,(size_t)c->journal_stat.st_size,&status)) goto done;
        c->seq=status.seq;
    }
    struct multios_txn_status s;
    if (header_valid(c) || context(c,&s,why,n)) goto done;
    *out=c;snprintf(why,n,"per-boot cooperating transaction held; no device authority");rc=0;
done:if (rc) { multios_txn_close(c);fail(why,n,"private lock/profile/boot/committed journal unavailable"); }return rc;
}
int multios_txn_acquire(const struct multios_txn_expected *e,struct multios_txn **out,char *why,size_t n) {
    if (out) *out=NULL;
    if (geteuid()) return fail(why,n,"root runtime required");
    int fd=open("/dev",O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);if (fd<0) return fail(why,n,"fixed dev runtime unavailable");
    int rc=acquire_at(fd,e,out,why,n,0);close(fd);return rc;
}
#ifdef MULTIOS_TXN_HOST_FIXTURE
int multios_txn_acquire_fixture(int parent,const struct multios_txn_expected *e,struct multios_txn **out,char *why,size_t n) {
    return acquire_at(parent,e,out,why,n,1);
}
#endif
int multios_txn_status(struct multios_txn *c,struct multios_txn_status *s,char *why,size_t n) {
    if (s) memset(s,0,sizeof(*s));
    return context(c,s,why,n);
}
int multios_txn_advance(struct multios_txn *c,const struct multios_txn_event *event,char *why,size_t n) {
    struct multios_txn_status s;if (context(c,&s,why,n)) return -1;
    if (transition(&s,event)) return fail(why,n,"invalid activation record order/role/device");
    unsigned char b[MAX_BYTES],r[RECORD]={0};size_t bytes=HEADER+(size_t)c->seq*RECORD;
    if (bytes+RECORD>sizeof(b) || read_all(c->journal,b,bytes)) return fail(why,n,"bounded journal append required");
    memcpy(r,"TXE1",4);p32(r+4,RECORD);p64(r+8,s.seq);p32(r+16,event->step);p32(r+20,event->role);
    p64(r+24,event->dev);p32(r+32,event->event_nr);p32(r+36,event->error);p32(r+60,crc(r,60));memcpy(b+bytes,r,RECORD);
    if (write_all(c->journal,r,RECORD) || fsync(c->journal) || commit_tail(c,b,bytes+RECORD,s.seq)) {
        c->poison=1;return fail(why,n,"append/independent commitment failed; preserve files");
    }
    c->seq=s.seq;return context(c,&s,why,n);
}
int multios_txn_identity(struct multios_txn *c,uint32_t role,char *name,size_t names,char *id,size_t ids,char *why,size_t n) {
    struct multios_txn_status s;if (context(c,&s,why,n)) return -1;
    if ((role!=1 && role!=2) || !name || names<128 || !id || ids<129) return fail(why,n,"bounded supported object role required");
    char nonce[33];for (unsigned i=0;i<16;i++) snprintf(nonce+2*i,3,"%02x",c->header[188+i]);
    int b=c->expected.operation==MULTIOS_TXN_ACTIVATE_B;
    snprintf(name,names,"%s",role==1 ? "multios_pool" : b ? "multios-data-b" : "multios-data-a");
    snprintf(id,ids,"multios-%s-%s-%s",c->expected.config_id,nonce,role==1 ? "pool" : b ? "b" : "a");return 0;
}
int multios_txn_observe(struct multios_txn *c,uint32_t role,const struct multios_dm_view *a,const struct multios_dm_view *b,
    struct multios_txn_association *out,char *why,size_t n) {
    if (out) *out=(struct multios_txn_association){.association=3,.preserve=1};
    if (!out) return fail(why,n,"object association output required");
    struct multios_txn_status s;struct multios_dm_expected e;struct multios_dm_decision d;
    if (context(c,&s,why,n) || multios_txn_identity(c,role,e.name,sizeof(e.name),e.uuid,sizeof(e.uuid),why,n) ||
        multios_dm_partial(a,b,&e,&d,why,n)) return -1;
    if (d.stage==MULTIOS_DM_ABSENT) { *out=(struct multios_txn_association){0};return 0; }
    if (!(s.intent_mask&(1u<<(role-1))) || d.stage==MULTIOS_DM_FOREIGN || d.stage==MULTIOS_DM_UNSTABLE || d.stage==MULTIOS_DM_INVALID) return 0;
    if (!(s.ack_mask&(1u<<(role-1)))) { *out=(struct multios_txn_association){.association=1,.preserve=1};return 0; }
    if (a->dev!=s.created_dev[role-1]) return 0;
    *out=(struct multios_txn_association){.association=2,.cleanup_candidate=d.stage==MULTIOS_DM_EMPTY,.preserve=1};return 0;
}
