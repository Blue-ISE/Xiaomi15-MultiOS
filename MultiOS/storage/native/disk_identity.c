/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "disk_identity.h"
#include <stdio.h>
#include <string.h>

static int refuse(char *why,size_t size,const char *message) {
    if (why && size) snprintf(why,size,"%s",message);
    return -1;
}
static int valid_identity(const struct multios_disk_identity *id) {
    if (!id->dev || !id->bytes || (id->logical!=512 && id->logical!=4096) || id->bytes%id->logical ||
        (id->provider!=MULTIOS_DISK_UFS && id->provider!=MULTIOS_DISK_RAM) || !id->wwid[0] || !memchr(id->wwid,0,256)) return 0;
    for (const char *p=id->wwid;*p;p++) if ((unsigned char)*p<32 || (unsigned char)*p>126) return 0;
    return 1;
}
int multios_disk_bind_current(const struct multios_disk_expect *permanent,const struct multios_disk_identity *observed,
    struct multios_disk_expect *out,char *why,size_t size) {
    /* Local copies also make successful in-place binding well defined. */
    struct multios_disk_expect bound;
    struct multios_disk_identity id;
    if (permanent) bound=*permanent;
    if (observed) id=*observed;
    if (out) memset(out,0,sizeof(*out));
    if (!permanent || !observed || !out || !why || !size || bound.identity.dev ||
        id.provider!=MULTIOS_DISK_UFS || bound.identity.provider!=MULTIOS_DISK_UFS || !valid_identity(&id))
        return refuse(why,size,"permanent dev=0 UFS expectation and current identity required");
    bound.identity.dev=id.dev;
    if (!valid_identity(&bound.identity) || id.bytes!=bound.identity.bytes || id.logical!=bound.identity.logical ||
        id.lun!=bound.identity.lun || strcmp(id.wwid,bound.identity.wwid) ||
        id.bytes!=bound.gpt.disk_bytes || id.logical!=bound.gpt.logical_bytes)
        return refuse(why,size,"stable UFS identity differs from permanent expectation");
    *out=bound;snprintf(why,size,"current dev bound; GPT/kernel audit still required");return 0;
}
static void guid_text(const unsigned char b[16],char text[64]) {
    snprintf(text,64,"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
        b[3],b[2],b[1],b[0],b[5],b[4],b[7],b[6],b[8],b[9],b[10],b[11],b[12],b[13],b[14],b[15]);
}
static int label(const unsigned char raw[72],char out[80]) {
    unsigned i=0;
    for (;i<36;i++) {
        if (raw[2*i+1]) return -1;
        unsigned char c=raw[2*i];if (!c) break;
        if (c<32 || c>126) return -1;
        out[i]=(char)c;
    }
    out[i]=0;return i ? 0 : -1;
}
int multios_disk_match(const struct multios_disk_identity *id,const struct multios_gpt_layout *g,
    const struct multios_block_snapshot *s,const struct multios_disk_expect *e,struct multios_disk_report *out,char *why,size_t size) {
    if (out) memset(out,0,sizeof(*out));
    if (!id || !g || !s || !e || !out || !why || !size || !s->count || s->count>MULTIOS_BLOCK_MAX ||
        !valid_identity(id) || !valid_identity(&e->identity)) return refuse(why,size,"bounded identity inputs required");
    if (id->dev!=e->identity.dev || id->bytes!=e->identity.bytes || id->logical!=e->identity.logical ||
        id->provider!=e->identity.provider || id->lun!=e->identity.lun || strcmp(id->wwid,e->identity.wwid) ||
        id->bytes!=e->gpt.disk_bytes || id->logical!=e->gpt.logical_bytes)
        return refuse(why,size,"observed disk identity differs from trusted expectation");
    if (multios_gpt_bind(g,&e->gpt,why,size)) return -1;
    unsigned roots=0,parts=0;
    for (size_t j=0;j<s->count;j++) {
        const struct multios_block_node *n=&s->nodes[j];
        if (n->dev==id->dev) {
            if (n->kind!=MULTIOS_BLOCK_DISK || n->parent || n->start512 || n->sectors512!=id->bytes/512 ||
                n->logical_bytes!=id->logical || n->opaque_backing) return refuse(why,size,"kernel parent differs from fd identity");
            roots++;
        }
        if (n->kind==MULTIOS_BLOCK_PARTITION && n->parent==id->dev) parts++;
    }
    if (roots!=1 || parts!=g->count) return refuse(why,size,"complete kernel partition set required");
    uint64_t matched[MULTIOS_GPT_MAX]={0};
    for (unsigned i=0;i<g->count;i++) {
        const struct multios_gpt_partition *p=&g->partitions[i];char uuid[64];guid_text(p->unique_guid,uuid);
        unsigned found=0;
        for (size_t j=0;j<s->count;j++) {
            const struct multios_block_node *n=&s->nodes[j];
            if (n->kind!=MULTIOS_BLOCK_PARTITION || n->parent!=id->dev) continue;
            if (!memchr(n->partuuid,0,sizeof(n->partuuid))) return refuse(why,size,"bounded kernel partition UUID required");
            if (!strcmp(n->partuuid,uuid)) {
                if (n->start512!=p->start512 || n->sectors512!=p->sectors512 || n->logical_bytes!=id->logical)
                    return refuse(why,size,"GPT and kernel partition geometry disagree");
                matched[i]=n->dev;found++;
            }
        }
        if (found!=1) return refuse(why,size,"GPT and kernel partition UUID set disagree");
    }
    struct multios_block_role roles[3]={0};
    unsigned count=multios_gpt_role_count(&e->gpt);
    for (unsigned i=0;i<count;i++) {
        const struct multios_gpt_partition *p=&e->gpt.roles[i];
        for (unsigned k=0;k<g->count;k++) if (!memcmp(p->unique_guid,g->partitions[k].unique_guid,16)) roles[i].dev=matched[k];
        roles[i].parent=id->dev;roles[i].parent_sectors512=id->bytes/512;roles[i].start512=p->start512;
        roles[i].sectors512=p->sectors512;roles[i].logical_bytes=id->logical;guid_text(p->unique_guid,roles[i].partuuid);
        if (label(p->name_utf16le,roles[i].partname)) return refuse(why,size,"protected role label must be printable ASCII");
    }
    unsigned unrelated;
    if (multios_block_audit(s,roles,&unrelated,why,size)) return -1;
    if (count==3) {
        struct multios_block_role backup_pair[2]={roles[2],roles[1]};
        if (multios_block_audit(s,backup_pair,&unrelated,why,size)) return -1;
    }
    struct multios_disk_report result={0};result.identity=*id;result.partitions=g->count;
    memcpy(result.disk_guid,g->disk_guid,16);for (unsigned i=0;i<3;i++) result.role_devs[i]=roles[i].dev;
    *out=result;snprintf(why,size,"read-only identity/GPT/kernel match; not a write grant");return 0;
}
