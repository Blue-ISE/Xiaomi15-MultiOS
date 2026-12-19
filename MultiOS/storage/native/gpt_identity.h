/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_GPT_IDENTITY_H
#define MULTIOS_GPT_IDENTITY_H
#include <stddef.h>
#include <stdint.h>

#define MULTIOS_GPT_MAX 256u
struct multios_gpt_view {
    uint64_t disk_bytes;
    uint32_t logical_bytes;
    const unsigned char *mbr,*primary,*backup,*primary_entries,*backup_entries;
    size_t mbr_bytes,primary_bytes,backup_bytes,primary_entry_bytes,backup_entry_bytes;
};
struct multios_gpt_partition {
    uint64_t start512,sectors512,attributes;
    unsigned char type_guid[16],unique_guid[16],name_utf16le[72];
};
struct multios_gpt_layout {
    uint64_t disk_bytes;
    uint32_t logical_bytes,count;
    unsigned char disk_guid[16];
    struct multios_gpt_partition partitions[MULTIOS_GPT_MAX];
};
/* Trusted manifest input, never filled from this same live observation.
 * roles: Thin Metadata, Pool Data, optional independent Backup, in order.
 * role_count=2 is the explicit external-backup contract; a zero third role
 * alone must never turn the legacy three-role contract into two roles. */
struct multios_gpt_expect {
    uint64_t disk_bytes;
    uint32_t logical_bytes;
    unsigned char disk_guid[16];
    struct multios_gpt_partition roles[3];
    uint32_t role_count; /* 0: legacy three roles; 2 or 3: explicit contract. */
};
static inline unsigned multios_gpt_role_count(const struct multios_gpt_expect *e) {
    if (!e) return 0;
    if (!e->role_count || e->role_count==3) return 3;
    if (e->role_count!=2) return 0;
    const unsigned char *p=(const unsigned char *)&e->roles[2];
    for (size_t i=0;i<sizeof(e->roles[2]);i++) if (p[i]) return 0;
    return 2;
}
/* Pure buffer checks only: no file/device opens, ioctls, writes or repairs.
 * view buffers must be distinct from output and remain unchanged throughout.
 * Success is structural consistency, not authentication or a write lease. */
int multios_gpt_validate(const struct multios_gpt_view *,struct multios_gpt_layout *,char *,size_t);
/* Boot-only compatibility: valid primary, valid backup header, byte-identical
 * tables; only the backup header's table CRC may be stale. Never for GPT writes. */
int multios_gpt_validate_runtime(const struct multios_gpt_view *,struct multios_gpt_layout *,char *,size_t);
/* Caller passes a layout from successful validate, then separately binds UFS
 * hardware identity and sysfs/FD observations before any future activation. */
int multios_gpt_bind(const struct multios_gpt_layout *,const struct multios_gpt_expect *,char *,size_t);
#endif
