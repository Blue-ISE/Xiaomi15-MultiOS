/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* GPT v1/128-byte entries only. Conservative checks, never automatic repair. */
#include "gpt_identity.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

static int refuse(char *why,size_t size,const char *reason) {
    if (why && size) snprintf(why,size,"%s",reason);
    return -1;
}
static uint32_t le32(const unsigned char *b) {
    return (uint32_t)b[0]|(uint32_t)b[1]<<8|(uint32_t)b[2]<<16|(uint32_t)b[3]<<24;
}
static uint64_t le64(const unsigned char *b) { return le32(b)|(uint64_t)le32(b+4)<<32; }
static int zero(const unsigned char *b,size_t size) {
    for (size_t i=0;i<size;i++) if (b[i]) return 0;
    return 1;
}
static uint32_t crc32(const unsigned char *b,size_t size) {
    uint32_t value=UINT32_MAX;
    for (size_t i=0;i<size;i++) {
        value^=b[i];
        for (unsigned j=0;j<8;j++) value=(value>>1)^(0xedb88320u&((uint32_t)0-(value&1u)));
    }
    return ~value;
}
struct header { uint64_t first,last,entries;uint32_t count,table_crc;unsigned char guid[16]; };
static int header(const unsigned char *raw,uint32_t sector,uint64_t total,int secondary,
                  struct header *out,char *why,size_t size) {
    if (memcmp(raw,"EFI PART",8) || le32(raw+8)!=0x10000 || le32(raw+12)!=92 || le32(raw+20) ||
        le32(raw+84)!=128 || !le32(raw+80) || le32(raw+80)>MULTIOS_GPT_MAX)
        return refuse(why,size,"GPT header unsupported/invalid");
    unsigned char copy[92];memcpy(copy,raw,sizeof(copy));memset(copy+16,0,4);
    if (crc32(copy,sizeof(copy))!=le32(raw+16)) return refuse(why,size,"header CRC mismatch");
    out->first=le64(raw+40);out->last=le64(raw+48);out->entries=le64(raw+72);
    out->count=le32(raw+80);out->table_crc=le32(raw+88);memcpy(out->guid,raw+56,16);
    uint64_t blocks=((uint64_t)out->count*128+sector-1)/sector;
    if (le64(raw+24)!=(secondary ? total-1 : 1) || le64(raw+32)!=(secondary ? 1 : total-1) ||
        out->first<2 || out->first>out->last || out->last>=total-1 ||
        out->entries<2 || out->entries>=total-1 || blocks>total-1-out->entries ||
        (secondary ? out->entries<=out->last : out->entries+blocks>out->first))
        return refuse(why,size,"GPT geometry invalid");
    return 0;
}
static int protective_mbr(const unsigned char *raw,uint64_t total,char *why,size_t size) {
    if (raw[510]!=0x55 || raw[511]!=0xaa) return refuse(why,size,"protective MBR signature invalid");
    unsigned found=0;
    for (unsigned i=0;i<4;i++) {
        const unsigned char *p=raw+446+16*i;
        if (zero(p,16)) continue;
        /* Vendor PMBR may use 512 units or saturate early. Never use this
         * size as disk geometry; require protection covering the logical disk. */
        uint32_t length=le32(p+12);
        if (++found!=1 || p[0] || p[4]!=0xee || le32(p+8)!=1 || !length ||
            (length!=UINT32_MAX && (uint64_t)length<total-1))
            return refuse(why,size,"protective MBR hybrid/coverage invalid");
    }
    return found==1 ? 0 : refuse(why,size,"protective MBR missing");
}
static int validate(const struct multios_gpt_view *v,struct multios_gpt_layout *out,char *why,size_t size,int runtime) {
    if (out) memset(out,0,sizeof(*out));
    if (!v || !out || !why || !size || !v->mbr || !v->primary || !v->backup ||
        !v->primary_entries || !v->backup_entries || (v->logical_bytes!=512 && v->logical_bytes!=4096) ||
        v->disk_bytes>INT64_MAX || v->disk_bytes%v->logical_bytes || v->disk_bytes/v->logical_bytes<6 ||
        v->mbr_bytes!=v->logical_bytes || v->primary_bytes!=v->logical_bytes || v->backup_bytes!=v->logical_bytes)
        return refuse(why,size,"bounded GPT buffers/geometry required");
    uint64_t total=v->disk_bytes/v->logical_bytes;struct header a,b;
    if (protective_mbr(v->mbr,total,why,size) || header(v->primary,v->logical_bytes,total,0,&a,why,size) ||
        header(v->backup,v->logical_bytes,total,1,&b,why,size)) return -1;
    if (v->primary_entry_bytes!=(size_t)a.count*128 || v->backup_entry_bytes!=(size_t)b.count*128)
        return refuse(why,size,"bounded GPT table length required");
    uint32_t primary_crc=crc32(v->primary_entries,v->primary_entry_bytes);
    uint32_t backup_crc=crc32(v->backup_entries,v->backup_entry_bytes);
    int stale_backup=runtime && primary_crc==a.table_crc && primary_crc==backup_crc &&
        v->primary_entry_bytes==v->backup_entry_bytes &&
        !memcmp(v->primary_entries,v->backup_entries,v->primary_entry_bytes);
    if (primary_crc!=a.table_crc || (backup_crc!=b.table_crc && !stale_backup)) {
        snprintf(why,size,"table CRC mismatch primary=%08x/%08x backup=%08x/%08x",
                 a.table_crc,primary_crc,b.table_crc,backup_crc);
        /* Failure-only bounded raw evidence. No reread, mutation or admission
         * fallback: retain exactly the bytes rejected by this observation. */
        for (unsigned copy=0;copy<2;copy++) {
            const unsigned char *table=copy ? v->backup_entries : v->primary_entries;
            unsigned count=copy ? b.count : a.count;
            for (unsigned row=0;row<count;row++) {
                const unsigned char *entry=table+128*row;
                if (zero(entry,128)) continue;
                char hex[257];
                for (unsigned k=0;k<128;k++) {
                    static const char digits[]="0123456789abcdef";
                    hex[2*k]=digits[entry[k]>>4];hex[2*k+1]=digits[entry[k]&15];
                }
                hex[256]=0;
                fprintf(stderr,"multios GPT rejected %c entry=%u raw=%s\n",copy ? 'b' : 'p',row+1,hex);
            }
        }
        return -1;
    }
    if (a.first!=b.first || a.last!=b.last || a.count!=b.count || memcmp(a.guid,b.guid,16) ||
        memcmp(v->primary_entries,v->backup_entries,v->primary_entry_bytes))
        return refuse(why,size,"GPT copies disagree");
    if (zero(a.guid,16)) return refuse(why,size,"disk GUID is zero");
    struct multios_gpt_layout result={.disk_bytes=v->disk_bytes,.logical_bytes=v->logical_bytes};
    memcpy(result.disk_guid,a.guid,16);
    for (unsigned i=0;i<a.count;i++) {
        const unsigned char *entry=v->primary_entries+128*i;
        /* Linux/P16 ignores a NULL type GUID even if vendor last_parti fields
         * remain. Whole-table CRC and byte comparison above still include it. */
        if (zero(entry,16)) continue;
        uint64_t first=le64(entry+32),last=le64(entry+40);
        if (first<a.first || first>last || last>a.last) return refuse(why,size,"partition range invalid");
        if (zero(entry+16,16) || !memcmp(entry+16,a.guid,16)) return refuse(why,size,"partition GUID invalid");
        struct multios_gpt_partition *p=&result.partitions[result.count];
        p->start512=first*(v->logical_bytes/512);p->sectors512=(last-first+1)*(v->logical_bytes/512);
        p->attributes=le64(entry+48);memcpy(p->type_guid,entry,16);memcpy(p->unique_guid,entry+16,16);
        memcpy(p->name_utf16le,entry+56,72);
        for (unsigned j=0;j<result.count;j++) {
            const struct multios_gpt_partition *other=&result.partitions[j];
            if (!memcmp(p->unique_guid,other->unique_guid,16)) return refuse(why,size,"partition GUID duplicated");
            if (p->start512<other->start512+other->sectors512 && other->start512<p->start512+p->sectors512)
                return refuse(why,size,"overlap between GPT partitions");
        }
        result.count++;
    }
    if (backup_crc!=b.table_crc)
        fprintf(stderr,"multios runtime GPT: valid primary and identical tables; backup table CRC stale recorded=%08x actual=%08x; no GPT repair\n",b.table_crc,backup_crc);
    *out=result;snprintf(why,size,"structurally valid GPT; not an identity/write grant");return 0;
}
int multios_gpt_validate(const struct multios_gpt_view *v,struct multios_gpt_layout *out,char *why,size_t size) {
    return validate(v,out,why,size,0);
}
static int same_partition(const struct multios_gpt_partition *a,const struct multios_gpt_partition *b) {
    return a->start512==b->start512 && a->sectors512==b->sectors512 && a->attributes==b->attributes &&
        !memcmp(a->type_guid,b->type_guid,16) && !memcmp(a->unique_guid,b->unique_guid,16) && !memcmp(a->name_utf16le,b->name_utf16le,72);
}
int multios_gpt_validate_runtime(const struct multios_gpt_view *v,struct multios_gpt_layout *out,char *why,size_t size) {
    return validate(v,out,why,size,1);
}
int multios_gpt_bind(const struct multios_gpt_layout *layout,const struct multios_gpt_expect *expected,char *why,size_t size) {
    if (!layout || !expected || !why || !size || !layout->count || layout->count>MULTIOS_GPT_MAX ||
        zero(expected->disk_guid,16) || layout->disk_bytes!=expected->disk_bytes || layout->logical_bytes!=expected->logical_bytes ||
        memcmp(layout->disk_guid,expected->disk_guid,16)) return refuse(why,size,"disk identity differs from trusted manifest");
    unsigned count=multios_gpt_role_count(expected);
    if (!count) return refuse(why,size,"invalid explicit role contract");
    for (unsigned i=0;i<count;i++) {
        const struct multios_gpt_partition *role=&expected->roles[i];
        if (zero(role->type_guid,16) || zero(role->unique_guid,16) || !role->sectors512)
            return refuse(why,size,"role identity incomplete");
        for (unsigned j=0;j<i;j++) if (!memcmp(role->unique_guid,expected->roles[j].unique_guid,16))
            return refuse(why,size,"role identity must be distinct");
        unsigned found=0;
        for (unsigned k=0;k<layout->count;k++) if (!memcmp(layout->partitions[k].unique_guid,role->unique_guid,16)) {
            if (!same_partition(&layout->partitions[k],role)) return refuse(why,size,"role identity differs from trusted manifest");
            found++;
        }
        if (found!=1) return refuse(why,size,"role identity missing/ambiguous");
    }
    snprintf(why,size,"bound GPT roles; UFS identity and write lease still required");return 0;
}
