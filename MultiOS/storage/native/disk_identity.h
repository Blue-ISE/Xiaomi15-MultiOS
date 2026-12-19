/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_DISK_IDENTITY_H
#define MULTIOS_DISK_IDENTITY_H
#include "block_graph.h"
#include "gpt_identity.h"
enum multios_disk_provider { MULTIOS_DISK_UFS=1,MULTIOS_DISK_RAM=2 };
struct multios_disk_identity {
    uint64_t dev,bytes,lun;
    uint32_t logical,provider;
    char wwid[256];
};
struct multios_disk_expect {
    struct multios_disk_identity identity;
    struct multios_gpt_expect gpt;
};
struct multios_disk_report {
    struct multios_disk_identity identity;
    uint64_t role_devs[3];
    uint32_t partitions;
    unsigned char disk_guid[16];
};
/* Pure match, supplied GPT layout must come from successful P21 validation.
 * Identity is observed input, not authenticated by this pure function. */
int multios_disk_match(const struct multios_disk_identity *,const struct multios_gpt_layout *,
    const struct multios_block_snapshot *,const struct multios_disk_expect *,struct multios_disk_report *,char *,size_t);
/* Copies and closes its OWN fd. Source fd must be O_RDONLY|O_DIRECT, non-O_PATH block.
 * Production UFS branch is query-only. RAM fixture requires a separate build.
 * Caller must keep the shared file-description status flags stable until return.
 * Two matching observations are NOT a lock/lease or activation grant. */
int multios_disk_read(int,const struct multios_disk_expect *,struct multios_disk_report *,char *,size_t);
/* Permanent UFS expectations use dev=0. Bind only the current observed dev_t;
 * stable WWID/LUN/geometry must match. Pure binding does not verify GPT or
 * authenticate the observation. The strict match/read APIs retain their rules. */
int multios_disk_bind_current(const struct multios_disk_expect *,const struct multios_disk_identity *,
    struct multios_disk_expect *,char *,size_t);
/* As read(), but observes a duplicated FD before binding a dev=0 expectation.
 * Reuses the full strict two-observation GPT/kernel audit. No lock/write grant. */
int multios_disk_read_stable(int,const struct multios_disk_expect *,struct multios_disk_report *,char *,size_t);
/* Boot activation only: same audit with the narrowly bounded stale backup CRC
 * compatibility from gpt_identity.h; both raw observations must still match. */
int multios_disk_read_boot(int,const struct multios_disk_expect *,struct multios_disk_report *,char *,size_t);
#endif
