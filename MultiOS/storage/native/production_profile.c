/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Trusted deployment contract for an existing single-A layout, not the RAM
 * profile parser. Production paths/provider/ID count are deliberately fixed. */
#define _GNU_SOURCE
#include "production_activation.h"
#include "txn_hash.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int fail(char *why,size_t n,const char *text) {
    errno=EINVAL;if (why && n) snprintf(why,n,"%s",text);return -1;
}
static int number(const char *s,uint64_t *out) {
    if (!*s || strlen(s)>20 || strspn(s,"0123456789")!=strlen(s)) return -1;
    errno=0;char *end;unsigned long long v=strtoull(s,&end,10);
    if (errno || *end) return -1;
    *out=v;return 0;
}
static int hex(const char *s,unsigned char *out,size_t n) {
    if (strlen(s)!=n*2 || strspn(s,"0123456789abcdef")!=n*2) return -1;
    for (size_t i=0;i<n;i++) {
        char pair[3]={s[i*2],s[i*2+1],0};out[i]=(unsigned char)strtoul(pair,NULL,16);
    }
    return 0;
}
static int nonzero(const unsigned char *p,size_t n) {
    unsigned v=0;for (size_t i=0;i<n;i++) v|=p[i];return !!v;
}
static int uuid(const char *s) {
    if (strlen(s)!=36) return -1;
    unsigned nonzero=0;
    for (unsigned i=0;i<36;i++) {
        if (i==8 || i==13 || i==18 || i==23) { if (s[i]!='-') return -1; }
        else { if (!strchr("0123456789abcdef",s[i])) return -1;nonzero|=(unsigned)(s[i]!='0'); }
    }
    return nonzero ? 0 : -1;
}
/* Necessary admission from the reviewed single-A metadata bound. This does
 * not attest to the installed kernel/checkpoint, trusted tree provenance,
 * maintenance isolation, filesystem ENOSPC or FBE. Those gates stay separate.
 * Iterated division avoids overflow in growing btree level denominators. */
static uint64_t tree_bound(uint64_t entries,uint64_t leaf_minimum) {
    uint64_t nodes=1;
    for (entries/=leaf_minimum;entries;entries/=84) nodes+=entries;
    return nodes;
}
static int metadata_capacity_geometry(const struct multios_thin_profile *p) {
    uint64_t block=(uint64_t)p->chunk_sectors*512;
    uint64_t physical=p->data_bytes/block,logical=p->sectors_a/p->chunk_sectors;
    uint64_t metadata=p->metadata_bytes/4096;
    uint64_t bitmaps=physical/16320+(physical%16320!=0);
    uint64_t meta_bitmaps=metadata/16320+(metadata%16320!=0);
    if (meta_bitmaps>255) return -1;
    /* Validated geometry bounds physical<=INT64_MAX/65536, logical<=2M,
     * metadata<=2^22, so all sums below are far below UINT64_MAX. */
    /* With two unshared IDs the total mappings cannot exceed physical chunks.
     * Sum(floor(n_i/k)) <= floor(sum(n_i)/k), with one extra mapping-tree root.
     * Keep an additional four structural nodes beyond the single-ID bound. */
    uint64_t mapping=p->id_b ? tree_bound(physical,84)+5 : tree_bound(logical,84);
    uint64_t cost=mapping+tree_bound(bitmaps,56)+bitmaps+meta_bitmaps+7;
    uint64_t reserve=metadata/10;
    if (reserve>MULTIOS_PRODUCTION_METADATA_RESERVE_BLOCKS_MAX)
        reserve=MULTIOS_PRODUCTION_METADATA_RESERVE_BLOCKS_MAX;
    return cost>reserve || metadata<cost+reserve+1 ? -1 : 0;
}
int multios_production_profile_parse(const char *body,size_t count,
    struct multios_production_profile *out,char *why,size_t n) {
    static const char *keys[]={"schema","config_id","tool_sha256","wwid","lun","disk_bytes","logical_bytes","disk_guid",
        "metadata_start512","metadata_sectors512","metadata_attributes","metadata_type_guid","metadata_unique_guid","metadata_name_utf16le",
        "data_start512","data_sectors512","data_attributes","data_type_guid","data_unique_guid","data_name_utf16le",
        "backup_start512","backup_sectors512","backup_attributes","backup_type_guid","backup_unique_guid","backup_name_utf16le",
        "chunk_sectors","low_water_blocks","id_a","sectors_a","id_b","sectors_b"};
    if (!body || !out || !why || !n || !count || count>16384 || memchr(body,0,count))
        return fail(why,n,"bounded non-NUL production profile required");
    char data[16385],*save=NULL;memcpy(data,body,count);data[count]=0;
    struct multios_production_profile p={0};uint32_t seen=0;unsigned schema=0;
    for (char *line=strtok_r(data,"\n",&save);line;line=strtok_r(NULL,"\n",&save)) {
        if (*line=='#') continue;
        char *value=strchr(line,'=');if (!value || !value[1]) return fail(why,n,"profile assignment required");
        *value++=0;unsigned k;
        for (k=0;k<sizeof(keys)/sizeof(keys[0]);k++) if (!strcmp(line,keys[k])) break;
        if (k==sizeof(keys)/sizeof(keys[0]) || (seen&(1u<<k))) return fail(why,n,"unknown or duplicate production profile key");
        seen|=1u<<k;uint64_t v=0;
        int numeric=k==0 || (k>=4 && k<=6) || (k>=8 && k<26 && (k-8)%6<3) || k>=26;
        if (numeric && number(value,&v)) return fail(why,n,"bounded unsigned decimal profile value required");
        if (k>=8 && k<26) {
            struct multios_gpt_partition *r=&p.disk.gpt.roles[(k-8)/6];
            switch ((k-8)%6) {
            case 0:r->start512=v;break;case 1:r->sectors512=v;break;case 2:r->attributes=v;break;
            case 3:if (hex(value,r->type_guid,16)) return fail(why,n,"raw lowercase type GUID required");break;
            case 4:if (hex(value,r->unique_guid,16)) return fail(why,n,"raw lowercase unique GUID required");break;
            case 5:if (hex(value,r->name_utf16le,72)) return fail(why,n,"complete raw GPT name required");break;
            }
            continue;
        }
        switch (k) {
        case 0:if (v!=1 && v!=2 && v!=3) return fail(why,n,"unsupported production schema");schema=(unsigned)v;break;
        case 1:if (uuid(value)) return fail(why,n,"canonical nonzero config UUID required");strcpy(p.transaction.config_id,value);break;
        case 2: {
            unsigned char raw[32];if (hex(value,raw,32) || !nonzero(raw,32)) return fail(why,n,"nonzero pinned tool digest required");
            strcpy(p.tool_sha256,value);break;
        }
        case 3: {
            size_t length=strlen(value);
            if (!length || length>=sizeof(p.disk.identity.wwid)) return fail(why,n,"bounded stable UFS WWID required");
            /* Identity only; never interpolate WWID into a pathname. Preserve
             * the reader's exact printable SCSI bytes, including spaces, '='
             * and literal backslash-zero from this device's archived stdout. */
            for (const char *q=value;*q;q++) if ((unsigned char)*q<32 || (unsigned char)*q>126)
                return fail(why,n,"printable exact stable UFS WWID required");
            strcpy(p.disk.identity.wwid,value);break;
        }
        case 4:p.disk.identity.lun=v;break;
        case 5:p.disk.identity.bytes=p.disk.gpt.disk_bytes=v;break;
        case 6:if (v!=512 && v!=4096) return fail(why,n,"UFS logical sector must be 512 or 4096");
            p.disk.identity.logical=p.disk.gpt.logical_bytes=(uint32_t)v;break;
        case 7:if (hex(value,p.disk.gpt.disk_guid,16)) return fail(why,n,"raw lowercase disk GUID required");break;
        case 26:if (v>UINT32_MAX) return fail(why,n,"thin chunk overflow");p.thin.chunk_sectors=(uint32_t)v;break;
        case 27:p.thin.low_water_blocks=v;break;
        case 28:if (v>0xffffff) return fail(why,n,"thin ID overflow");p.thin.id_a=(uint32_t)v;break;
        case 29:p.thin.sectors_a=v;break;
        case 30:if (v>0xffffff) return fail(why,n,"thin peer ID overflow");p.thin.id_b=(uint32_t)v;break;
        case 31:p.thin.sectors_b=v;break;
        default:return fail(why,n,"unexpected production field");
        }
    }
    uint32_t required=schema==3 ? UINT32_MAX : (1u<<30)-1;
    if (schema>=2) required&=~(((1u<<6)-1)<<20);
    if (seen!=required) return fail(why,n,"complete explicit production identity/geometry required");
    p.disk.gpt.role_count=schema>=2 ? 2 : 3;
#ifdef MULTIOS_PRODUCTION_SLOT_B
    if (schema!=3) return fail(why,n,"fixed B caller requires explicit dual-ID schema");
#endif
    if (!p.disk.identity.bytes || p.disk.identity.bytes>INT64_MAX || p.disk.identity.bytes%p.disk.identity.logical ||
        !nonzero(p.disk.gpt.disk_guid,16)) return fail(why,n,"invalid UFS disk geometry or GUID");
    uint64_t disk_sectors=p.disk.identity.bytes/512;
    for (unsigned i=0;i<p.disk.gpt.role_count;i++) {
        struct multios_gpt_partition *r=&p.disk.gpt.roles[i];
        if (!r->start512 || !r->sectors512 || r->start512>disk_sectors || r->sectors512>disk_sectors-r->start512 ||
            r->start512%(p.disk.identity.logical/512) || r->sectors512%(p.disk.identity.logical/512) ||
            !nonzero(r->type_guid,16) || !nonzero(r->unique_guid,16) || !nonzero(r->name_utf16le,72))
            return fail(why,n,"invalid role identity/geometry");
        for (unsigned j=0;j<i;j++) {
            const struct multios_gpt_partition *s=&p.disk.gpt.roles[j];
            if ((r->start512<s->start512+s->sectors512 && s->start512<r->start512+r->sectors512) ||
                !memcmp(r->unique_guid,s->unique_guid,16) || !memcmp(r->name_utf16le,s->name_utf16le,72))
                return fail(why,n,"overlapping or ambiguous roles");
        }
    }
    p.thin.metadata_bytes=p.disk.gpt.roles[0].sectors512*512;
    p.thin.data_bytes=p.disk.gpt.roles[1].sectors512*512;
    if (schema>=2 && p.thin.sectors_a!=p.disk.gpt.roles[1].sectors512)
        return fail(why,n,"shared-pool A logical capacity must equal full physical Pool");
    if (schema==3 && (p.thin.id_a!=1 || p.thin.id_b!=2 || p.thin.sectors_b!=p.thin.sectors_a))
        return fail(why,n,"dual-ID contract requires ID1 A and ID2 B equal to physical Pool");
    uint64_t block=(uint64_t)p.thin.chunk_sectors*512;
    if (p.thin.metadata_bytes<(4u<<20) || p.thin.metadata_bytes>(UINT64_C(16)<<30) || p.thin.metadata_bytes%4096 ||
        p.thin.chunk_sectors<128 || p.thin.chunk_sectors>2097152 || p.thin.chunk_sectors%128 ||
        !p.thin.data_bytes || p.thin.data_bytes%block || !p.thin.low_water_blocks ||
        p.thin.low_water_blocks>=p.thin.data_bytes/block || !p.thin.id_a ||
        !p.thin.sectors_a || p.thin.sectors_a>(UINT64_C(1)<<45) || p.thin.sectors_a%p.thin.chunk_sectors)
        return fail(why,n,"invalid existing single-A thin geometry");
    if (p.thin.sectors_a/p.thin.chunk_sectors>MULTIOS_PRODUCTION_MAPPING_RECORDS_MAX)
        return fail(why,n,"complete LV exceeds cold mapping budget; choose supported LV/chunk geometry");
    if (metadata_capacity_geometry(&p.thin))
        return fail(why,n,"metadata capacity bound fails; choose supported single-A N/P/M/chunk geometry");
    p.disk.identity.provider=MULTIOS_DISK_UFS;p.transaction.operation=MULTIOS_TXN_ACTIVATE_A;
#ifdef MULTIOS_PRODUCTION_SLOT_B
    /* Internally existing_activation operates on one selected volume. Its
     * legacy id_a/sectors_a fields carry that selected volume after parsing. */
    uint32_t id=p.thin.id_a;p.thin.id_a=p.thin.id_b;p.thin.id_b=id;
    uint64_t sectors=p.thin.sectors_a;p.thin.sectors_a=p.thin.sectors_b;p.thin.sectors_b=sectors;
    p.transaction.operation=MULTIOS_TXN_ACTIVATE_B;
#endif
    unsigned char digest[32];multios_txn_sha256(body,count,digest);
    for (unsigned i=0;i<32;i++) snprintf(p.transaction.profile_sha256+i*2,3,"%02x",digest[i]);
    *out=p;snprintf(why,n,"single-A UFS deployment contract parsed; not a write grant");return 0;
}
int multios_production_profile_read(int fd,struct multios_production_profile *out,char *why,size_t n) {
    struct stat first,last;int flags=fcntl(fd,F_GETFL);
    if (flags<0 || (flags&O_ACCMODE)!=O_RDONLY || (flags&O_PATH) || fstat(fd,&first) || !S_ISREG(first.st_mode) ||
        first.st_uid || first.st_gid || (first.st_mode&07777)!=0444 || first.st_nlink!=1 ||
        first.st_size<=0 || first.st_size>16384) return fail(why,n,"root-owned 0444 single-link regular profile required");
    char body[16385];size_t used=0;
    while (used<(size_t)first.st_size) {
        ssize_t count=pread(fd,body+used,(size_t)first.st_size-used,(off_t)used);
        if (count<0 && errno==EINTR) continue;
        if (count<=0) return fail(why,n,"complete trusted profile read required");
        used+=(size_t)count;
    }
    if (fstat(fd,&last) || first.st_dev!=last.st_dev || first.st_ino!=last.st_ino || first.st_size!=last.st_size ||
        first.st_mode!=last.st_mode || first.st_uid!=last.st_uid || first.st_gid!=last.st_gid ||
        first.st_nlink!=last.st_nlink || first.st_mtim.tv_sec!=last.st_mtim.tv_sec || first.st_mtim.tv_nsec!=last.st_mtim.tv_nsec ||
        first.st_ctim.tv_sec!=last.st_ctim.tv_sec || first.st_ctim.tv_nsec!=last.st_ctim.tv_nsec)
        return fail(why,n,"trusted profile changed during read");
    return multios_production_profile_parse(body,used,out,why,n);
}
