/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* P25's existing-ID sequence, with fixture initialization/cleanup omitted. */
#define _GNU_SOURCE
#include "existing_activation.h"
#include <errno.h>
#include <linux/dm-ioctl.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/sysmacros.h>
#include <sys/types.h>

union reply { struct dm_ioctl d; unsigned char bytes[16384]; };
struct activation {
    int fd;struct multios_txn *txn;const struct multios_thin_profile *profile;
    struct multios_existing_result *out;char *why;size_t size;
    char pool_params[256],a_params[128];
};
static int overlaps(const void *x,size_t xs,const void *y,size_t ys) {
    if (!x || !y || !xs || !ys) return 0;
    uintptr_t a=(uintptr_t)x,b=(uintptr_t)y;
    return a<=b ? b-a<xs : a-b<ys;
}
static int fail(struct activation *a,int error,const char *message) {
    errno=error;if (a->why && a->size) snprintf(a->why,a->size,"%s",message);return -1;
}
static void header(union reply *b,const struct multios_existing_object *o,int uuid) {
    memset(b,0,sizeof(*b));b->d.version[0]=DM_VERSION_MAJOR;b->d.version[1]=DM_VERSION_MINOR;b->d.version[2]=DM_VERSION_PATCHLEVEL;
    b->d.data_size=sizeof(*b);b->d.data_start=sizeof(b->d);
    snprintf(b->d.name,sizeof(b->d.name),"%s",o->name);
    if (uuid) snprintf(b->d.uuid,sizeof(b->d.uuid),"%s",o->uuid);
}
static int request(struct activation *a,unsigned long op,union reply *b) {
    /* No message, remove, rename, metadata initialization, or ID creation ABI. */
    if (op!=DM_DEV_STATUS && op!=DM_DEV_CREATE && op!=DM_TABLE_LOAD && op!=DM_DEV_SUSPEND && op!=DM_TABLE_STATUS)
        return fail(a,EINVAL,"unsupported DM operation");
    if (ioctl(a->fd,op,&b->d)) return fail(a,errno ? errno : EIO,"device-mapper request failed; preserve objects");
    if (b->d.version[0]!=DM_VERSION_MAJOR || b->d.data_size<offsetof(struct dm_ioctl,data) || b->d.data_size>sizeof(*b) ||
        b->d.data_start<sizeof(b->d) || b->d.data_start>sizeof(*b) || (b->d.flags&DM_BUFFER_FULL_FLAG) ||
        !memchr(b->d.name,0,sizeof(b->d.name)) || !memchr(b->d.uuid,0,sizeof(b->d.uuid)))
        return fail(a,EPROTO,"invalid DM response; preserve unacknowledged objects");
    return 0;
}
static int advance(struct activation *a,unsigned step,unsigned role,uint64_t dev,unsigned error) {
    struct multios_txn_event event={.step=step,.role=role,.dev=dev,.error=error};
    if (multios_txn_advance(a->txn,&event,a->why,a->size)) { errno=EIO;return -1; }
    a->out->last_step=step;return 0;
}
static int absent(struct activation *a,unsigned side) {
    union reply b;header(&b,&a->out->objects[side],0);
    if (request(a,DM_DEV_STATUS,&b)) return errno==ENXIO ? 0 : -1;
    return fail(a,EEXIST,"DM name already present; preserve existing object");
}
static int identity(struct activation *a,unsigned side,const union reply *b) {
    const struct multios_existing_object *o=&a->out->objects[side];
    if (!b->d.dev || (o->dev && o->dev!=b->d.dev) || strcmp(b->d.name,o->name) || strcmp(b->d.uuid,o->uuid))
        return fail(a,EPROTO,"DM object identity changed; preserve objects");
    return 0;
}
static int create(struct activation *a,unsigned side) {
    if (absent(a,side)) return -1;
    union reply b;header(&b,&a->out->objects[side],1);
    if (request(a,DM_DEV_CREATE,&b)) return -1;
    /* Keep the CREATE receipt even when identity validation/journal append fails. */
    a->out->objects[side].dev=b.d.dev;
    if (identity(a,side,&b)) return -1;
    if (side && b.d.dev==a->out->objects[0].dev) return fail(a,EPROTO,"Pool and A devices collide");
    return advance(a,side ? MULTIOS_TXN_A_CREATED : MULTIOS_TXN_POOL_CREATED,side+1,b.d.dev,0);
}
static int load_resume(struct activation *a,unsigned side) {
    const struct multios_existing_object *o=&a->out->objects[side];
    unsigned step=side ? MULTIOS_TXN_A_LOAD_INTENT : MULTIOS_TXN_POOL_LOAD_INTENT;
    if (advance(a,step,side+1,o->dev,0)) return -1;
    union reply b;header(&b,o,0);b.d.target_count=1;
    struct dm_target_spec *t=(void *)(b.bytes+b.d.data_start);
    const char *params=side ? a->a_params : a->pool_params;
    t->length=side ? a->profile->sectors_a : a->profile->data_bytes/512;
    snprintf(t->target_type,sizeof(t->target_type),"%s",side ? "thin" : "thin-pool");
    t->next=(uint32_t)((sizeof(*t)+strlen(params)+1+7)&~(size_t)7);memcpy(t+1,params,strlen(params)+1);
    if (request(a,DM_TABLE_LOAD,&b) || identity(a,side,&b) || advance(a,step+1,side+1,o->dev,0) ||
        advance(a,step+2,side+1,o->dev,0)) return -1;
    header(&b,o,0);
    if (request(a,DM_DEV_SUSPEND,&b) || identity(a,side,&b)) return -1;
    return advance(a,step+3,side+1,o->dev,0);
}
static int table(struct activation *a,unsigned side,int info,char *out,size_t size) {
    union reply b;header(&b,&a->out->objects[side],0);if (!info) b.d.flags=DM_STATUS_TABLE_FLAG;
    if (request(a,DM_TABLE_STATUS,&b) || identity(a,side,&b)) return -1;
    if (b.d.target_count!=1 || !(b.d.flags&DM_ACTIVE_PRESENT_FLAG) ||
        (b.d.flags&(DM_SUSPEND_FLAG|DM_INACTIVE_PRESENT_FLAG|DM_READONLY_FLAG)) || b.d.data_start>b.d.data_size ||
        b.d.data_start%_Alignof(struct dm_target_spec) || b.d.data_size-b.d.data_start<sizeof(struct dm_target_spec)+1)
        return fail(a,EPROTO,"DM table state invalid");
    struct dm_target_spec *t=(void *)(b.bytes+b.d.data_start);const char *params=(const char *)(t+1);
    size_t available=b.d.data_size-b.d.data_start-sizeof(*t);
    uint64_t sectors=side ? a->profile->sectors_a : a->profile->data_bytes/512;
    if (t->sector_start || t->length!=sectors || !memchr(t->target_type,0,sizeof(t->target_type)) ||
        strcmp(t->target_type,side ? "thin" : "thin-pool") || !memchr(params,0,available) || strlen(params)>=size)
        return fail(a,EPROTO,"DM table geometry or payload differs");
    snprintf(out,size,"%s",params);size_t n=strlen(out);while (n && out[n-1]==' ') out[--n]=0;
    if (!info && strcmp(out,side ? a->a_params : a->pool_params)) return fail(a,EPROTO,"DM table parameters differ");
    return 0;
}
static int pool_status(struct activation *a) {
    char text[1025];struct multios_thin_status s;
    if (table(a,0,0,text,sizeof(text)) || table(a,0,1,text,sizeof(text))) return -1;
    if (multios_thin_parse_status(text,a->profile,&s,a->why,a->size)) { errno=EPROTO;return -1; }
    /* The caller's cold audit admits exactly one unshared ID A. When A and
     * Pool have identical lengths, zero unmapped physical chunks is a valid
     * steady state: existing mappings remain writable and discard recycles
     * them. Keep the free-space gate for every other virtual geometry. */
    int equal_size=!a->profile->id_b && a->profile->sectors_a==a->profile->data_bytes/512;
    if (strcmp(s.mode,"rw") || s.needs_check || s.discard_passdown || s.error_if_no_space ||
        (!s.data_free_bytes && !equal_size) || !s.metadata_free_bytes)
        return fail(a,EPROTO,"Pool is unhealthy or has no admissible free capacity");
    return 0;
}
static int inputs(struct activation *a,const struct multios_disk_expect *e,const struct multios_disk_report *r) {
    const struct multios_thin_profile *p=a->profile;
    if (!e || !r || !p || a->fd<0 || !a->txn || !a->why || !a->size)
        return fail(a,EINVAL,"complete existing-activation context required");
    unsigned count=multios_gpt_role_count(&e->gpt);
    if (!count || (count==2 && r->role_devs[2])) return fail(a,EPROTO,"invalid explicit role contract");
    if (e->identity.dev || e->identity.provider!=MULTIOS_DISK_UFS || r->identity.provider!=MULTIOS_DISK_UFS || !r->identity.dev ||
        !e->identity.wwid[0] || !memchr(e->identity.wwid,0,sizeof(e->identity.wwid)) ||
        !memchr(r->identity.wwid,0,sizeof(r->identity.wwid)) || strcmp(e->identity.wwid,r->identity.wwid) ||
        e->identity.lun!=r->identity.lun || e->identity.bytes!=r->identity.bytes || e->identity.logical!=r->identity.logical ||
        e->identity.bytes!=e->gpt.disk_bytes || e->identity.logical!=e->gpt.logical_bytes ||
        !e->identity.bytes || (e->identity.logical!=512 && e->identity.logical!=4096) || r->partitions<count ||
        memcmp(e->gpt.disk_guid,r->disk_guid,16)) return fail(a,EPROTO,"trusted UFS identity or GPT report differs");
    unsigned guid=0;for (unsigned i=0;i<16;i++) guid|=e->gpt.disk_guid[i];
    if (!guid) return fail(a,EPROTO,"nonzero trusted disk GUID required");
    for (unsigned i=0;i<count;i++) {
        const struct multios_gpt_partition *role=&e->gpt.roles[i];
        if (!r->role_devs[i] || r->role_devs[i]==r->identity.dev || !role->start512 || !role->sectors512 ||
            role->start512>e->identity.bytes/512 || role->sectors512>e->identity.bytes/512-role->start512)
            return fail(a,EPROTO,"role geometry or observed device invalid");
        for (unsigned j=0;j<i;j++) {
            const struct multios_gpt_partition *other=&e->gpt.roles[j];
            if (r->role_devs[i]==r->role_devs[j] || (role->start512<other->start512+other->sectors512 && other->start512<role->start512+role->sectors512))
                return fail(a,EPROTO,"role identities or geometry overlap");
        }
    }
    if (p->metadata_bytes!=e->gpt.roles[0].sectors512*512 || p->data_bytes!=e->gpt.roles[1].sectors512*512 ||
        p->metadata_bytes<(4u<<20) || p->metadata_bytes>(UINT64_C(16)<<30) || p->metadata_bytes%4096 ||
        p->chunk_sectors<128 || p->chunk_sectors>2097152 || p->chunk_sectors%128 ||
        !p->data_bytes || p->data_bytes%((uint64_t)p->chunk_sectors*512) || !p->low_water_blocks ||
        p->low_water_blocks>=p->data_bytes/((uint64_t)p->chunk_sectors*512) || !p->id_a || p->id_a>0xffffff ||
        !p->sectors_a || p->sectors_a%8 || p->sectors_a>(UINT64_C(1)<<45))
        return fail(a,EPROTO,"existing Thin A geometry differs from trusted roles");
    return 0;
}
int multios_existing_activate(int fd,struct multios_txn *txn,const struct multios_thin_profile *p,
    const struct multios_disk_expect *e,const struct multios_disk_report *r,
    struct multios_existing_result *out,char *why,size_t n) {
    if (!out || overlaps(out,sizeof(*out),p,sizeof(*p)) || overlaps(out,sizeof(*out),e,sizeof(*e)) ||
        overlaps(out,sizeof(*out),r,sizeof(*r)) || overlaps(out,sizeof(*out),why,n) ||
        overlaps(why,n,p,sizeof(*p)) || overlaps(why,n,e,sizeof(*e)) || overlaps(why,n,r,sizeof(*r))) {
        errno=EINVAL;return -1;
    }
    memset(out,0,sizeof(*out));
    struct activation a={.fd=fd,.txn=txn,.profile=p,.out=out,.why=why,.size=n};
    if (inputs(&a,e,r)) { out->failure_errno=(uint32_t)errno;return -1; }
    struct multios_txn_status status;
    if (multios_txn_status(txn,&status,why,n)) { out->failure_errno=EIO;errno=EIO;return -1; }
    out->last_step=status.step;
    if (status.seq || status.reopened || status.step || status.startup_ready) {
        out->failure_errno=EBUSY;return fail(&a,EBUSY,"fresh cooperating journal required; preserve prior objects");
    }
    for (unsigned i=0;i<2;i++) {
        struct multios_existing_object *o=&out->objects[i];
        if (multios_txn_identity(txn,i+1,o->name,sizeof(o->name),o->uuid,sizeof(o->uuid),why,n)) {
            out->failure_errno=EIO;errno=EIO;return -1;
        }
    }
    /* Check both names before any mutation, then recheck immediately at CREATE. */
    if (absent(&a,0) || absent(&a,1)) { out->failure_errno=(uint32_t)errno;return -1; }
    /* Retain thin discard recycling and upstream's default queued-no-space
     * handling: old/current transaction space need not be reusable yet. */
    snprintf(a.pool_params,sizeof(a.pool_params),"%u:%u %u:%u %u %llu 1 no_discard_passdown",
        major((dev_t)r->role_devs[0]),minor((dev_t)r->role_devs[0]),major((dev_t)r->role_devs[1]),minor((dev_t)r->role_devs[1]),
        p->chunk_sectors,(unsigned long long)p->low_water_blocks);
    if (advance(&a,MULTIOS_TXN_PREFLIGHT,0,0,0) || advance(&a,MULTIOS_TXN_POOL_INTENT,1,0,0) ||
        create(&a,0) || load_resume(&a,0) || pool_status(&a) || advance(&a,MULTIOS_TXN_A_INTENT,2,0,0) || create(&a,1)) goto abort;
    snprintf(a.a_params,sizeof(a.a_params),"%u:%u %u",major((dev_t)out->objects[0].dev),minor((dev_t)out->objects[0].dev),p->id_a);
    if (load_resume(&a,1) || pool_status(&a)) goto abort;
    char text[1025];if (table(&a,1,0,text,sizeof(text)) || advance(&a,MULTIOS_TXN_VERIFIED,0,0,0)) goto abort;
    out->mappings_verified=1;snprintf(why,n,"existing Pool and ID A mappings verified; startup authority withheld");return 0;
abort: {
    int error=errno ? errno : EIO;char original[256];snprintf(original,sizeof(original),"%s",why);
    out->failure_errno=(uint32_t)error;
    /* Best effort ABORT cannot cure a poisoned journal; never delete objects. */
    if (!multios_txn_status(txn,&status,why,n) && status.step<MULTIOS_TXN_VERIFIED)
        (void)advance(&a,MULTIOS_TXN_ABORT,0,0,(unsigned)error);
    snprintf(why,n,"%s",original);errno=error;return -1;
    }
}
