/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "block_graph.h"
#include <stdio.h>
#include <string.h>

static int refuse(char *why,size_t size,const char *text) {
    if (why && size) snprintf(why,size,"%s",text);
    return -1;
}
static int index_of(const struct multios_block_snapshot *s,uint64_t dev) {
    for (size_t i=0;i<s->count;i++) if (s->nodes[i].dev==dev) return (int)i;
    return -1;
}
static int terminated(const char *s,size_t size) { return memchr(s,0,size)!=NULL; }
static int uuid_valid(const char *s) {
    if (!terminated(s,64) || strlen(s)!=36) return 0;
    int nonzero=0;
    for (unsigned i=0;i<36;i++) {
        if (i==8 || i==13 || i==18 || i==23) { if (s[i]!='-') return 0; }
        else { if (!((s[i]>='0' && s[i]<='9') || (s[i]>='a' && s[i]<='f'))) return 0;if (s[i]!='0') nonzero=1; }
    }
    return nonzero;
}
static int overlap(uint64_t a,uint64_t an,uint64_t b,uint64_t bn) {
    /* All geometries are bounded before use, so these additions cannot wrap. */
    return a<b+bn && b<a+an;
}
static unsigned touches(const struct multios_block_node *n,const struct multios_block_role roles[2]) {
    uint64_t root=n->kind==MULTIOS_BLOCK_DISK ? n->dev : n->parent;
    unsigned bits=0;
    for (unsigned i=0;i<2;i++) if (root==roles[i].parent && overlap(n->start512,n->sectors512,roles[i].start512,roles[i].sectors512)) bits|=1u<<i;
    return bits;
}
static int walk(const struct multios_block_snapshot *s,unsigned i,const struct multios_block_role roles[2],
                unsigned char state[MULTIOS_BLOCK_MAX],unsigned masks[MULTIOS_BLOCK_MAX]) {
    if (state[i]==1) return -1;
    if (state[i]==2) return 0;
    state[i]=1;
    const struct multios_block_node *n=&s->nodes[i];
    unsigned mask=0;
    if (n->kind!=MULTIOS_BLOCK_DM && n->kind!=MULTIOS_BLOCK_LOOP) mask=touches(n,roles);
    else for (unsigned k=0;k<n->ndeps;k++) {
        int child=index_of(s,n->deps[k]);
        if (child<0 || walk(s,(unsigned)child,roles,state,masks)) return -1;
        mask|=masks[child];
    }
    masks[i]=mask;state[i]=2;return 0;
}
int multios_block_audit(const struct multios_block_snapshot *s,const struct multios_block_role roles[2],
                        unsigned *unrelated,char *why,size_t size) {
    if (unrelated) *unrelated=0;
    if (!s || !roles || !unrelated || !why || !size || !s->count || s->count>MULTIOS_BLOCK_MAX)
        return refuse(why,size,"bounded complete snapshot required");
    for (size_t i=0;i<s->count;i++) {
        const struct multios_block_node *n=&s->nodes[i];
        if (!n->dev || (!n->sectors512 && n->kind!=MULTIOS_BLOCK_DM) || n->start512>UINT64_MAX-n->sectors512 ||
            !terminated(n->name,sizeof(n->name)) || !n->name[0] ||
            !terminated(n->partname,sizeof(n->partname)) || !terminated(n->partuuid,sizeof(n->partuuid)) ||
            n->logical_bytes<512 || n->logical_bytes>65536 || (n->logical_bytes&(n->logical_bytes-1)) ||
            n->mounted>1 || n->read_only>1 || n->ndeps>MULTIOS_BLOCK_DEPS)
            return refuse(why,size,"invalid node or geometry");
        if (n->opaque_backing) return refuse(why,size,"unmodelled file/stacked block backing");
        for (size_t j=0;j<i;j++) if (s->nodes[j].dev==n->dev ||
            (s->nodes[j].kind==MULTIOS_BLOCK_DM && n->kind==MULTIOS_BLOCK_DM && !strcmp(s->nodes[j].name,n->name)))
            return refuse(why,size,"duplicate block identity");
        if (n->kind==MULTIOS_BLOCK_DM) {
            int empty=!n->sectors512;
            if ((empty ? n->active || n->mounted || n->ndeps || n->inactive>1 :
                         !n->active || n->active>1 || n->inactive) ||
                n->suspended || n->parent || n->start512)
                return refuse(why,size,"DM state is not stable active");
            if (!strcmp(n->name,"multios_pool") || !strcmp(n->name,"multios-data-a") || !strcmp(n->name,"multios-data-b"))
                return refuse(why,size,"pool/LV must be inactive for this preflight");
            for (unsigned k=0;k<n->ndeps;k++) for (unsigned j=0;j<k;j++) if (n->deps[k]==n->deps[j])
                return refuse(why,size,"duplicate dependency");
            for (unsigned k=0;k<n->ndeps;k++) {
                int child=index_of(s,n->deps[k]);
                if (child<0 || !s->nodes[child].sectors512) return refuse(why,size,"missing/empty block dependency");
            }
        } else if (n->kind==MULTIOS_BLOCK_LOOP) {
            if (!n->read_only || !(n->loop_flags&1u) || !n->backing_inode || n->ndeps!=1 ||
                n->parent || n->start512 || n->active || n->inactive || n->suspended ||
                n->sectors512>UINT64_MAX/512 || n->loop_offset>UINT64_MAX-n->sectors512*512 ||
                (n->loop_limit && n->sectors512>n->loop_limit/512))
                return refuse(why,size,"unmodelled loop backing or mutable loop");
            int child=index_of(s,n->deps[0]);
            if (child<0 || !s->nodes[child].sectors512) return refuse(why,size,"missing loop filesystem backing");
        } else {
            if (n->ndeps) return refuse(why,size,"raw device cannot hide dependencies");
            if (n->kind==MULTIOS_BLOCK_DISK) {
                if (n->parent || n->start512) return refuse(why,size,"invalid whole disk");
            } else if (n->kind==MULTIOS_BLOCK_PARTITION) {
                int p=index_of(s,n->parent);
                if (p<0 || s->nodes[p].kind!=MULTIOS_BLOCK_DISK || !n->start512 ||
                    n->logical_bytes!=s->nodes[p].logical_bytes ||
                    n->start512>s->nodes[p].sectors512 || n->sectors512>s->nodes[p].sectors512-n->start512 ||
                    n->start512%(n->logical_bytes/512) || n->sectors512%(n->logical_bytes/512))
                    return refuse(why,size,"partition parent/range/logical sector mismatch");
            } else return refuse(why,size,"unknown node kind");
        }
    }
    for (unsigned k=0;k<2;k++) {
        const struct multios_block_role *r=&roles[k];
        if (!terminated(r->partname,sizeof(r->partname)) || !r->partname[0] || !uuid_valid(r->partuuid))
            return refuse(why,size,"canonical nonzero role UUID and label required");
        unsigned matches=0;
        for (size_t j=0;j<s->count;j++) if (s->nodes[j].kind==MULTIOS_BLOCK_PARTITION && !strcmp(s->nodes[j].partuuid,r->partuuid)) matches++;
        if (matches!=1) return refuse(why,size,"ambiguous protected partition UUID");
        int i=index_of(s,r->dev),p=index_of(s,r->parent);
        if (i<0 || p<0) return refuse(why,size,"missing role or parent");
        const struct multios_block_node *n=&s->nodes[i],*parent=&s->nodes[p];
        if (n->kind!=MULTIOS_BLOCK_PARTITION || parent->kind!=MULTIOS_BLOCK_DISK ||
            n->parent!=r->parent || parent->sectors512!=r->parent_sectors512 || n->read_only || parent->read_only ||
            n->start512!=r->start512 || n->sectors512!=r->sectors512 || n->logical_bytes!=r->logical_bytes ||
            strcmp(n->partuuid,r->partuuid) || strcmp(n->partname,r->partname))
            return refuse(why,size,"protected role identity or geometry differs");
    }
    if (roles[0].dev==roles[1].dev || !strcmp(roles[0].partuuid,roles[1].partuuid))
        return refuse(why,size,"roles must have distinct identities");
    if (roles[0].parent==roles[1].parent && overlap(roles[0].start512,roles[0].sectors512,roles[1].start512,roles[1].sectors512))
        return refuse(why,size,"protected roles overlap");
    unsigned char state[MULTIOS_BLOCK_MAX]={0};unsigned masks[MULTIOS_BLOCK_MAX]={0},allowed=0;
    for (size_t i=0;i<s->count;i++) {
        if (walk(s,(unsigned)i,roles,state,masks)) return refuse(why,size,"missing/cyclic block dependency");
        if (s->nodes[i].kind==MULTIOS_BLOCK_DM) {
            if (masks[i]) return refuse(why,size,"DM dependency reaches protected range");
            allowed++;
        } else if (s->nodes[i].kind==MULTIOS_BLOCK_LOOP && masks[i]) {
            return refuse(why,size,"loop filesystem backing reaches protected range");
        } else if (s->nodes[i].mounted && masks[i]) return refuse(why,size,"mounted device overlaps protected range");
    }
    *unrelated=allowed;snprintf(why,size,"snapshot clear; not an activation authorization");return 0;
}
