/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_SHARED_BOOT_H
#define MULTIOS_SHARED_BOOT_H
#include "production_activation.h"

/* Per-boot cold peer accounting, not a live capacity sample or write lease.
 * Build only while the trusted caller holds its cold-audit/activation FDs.
 * Runtime users must additionally observe the same live DM identity, tables
 * and single selected holder: a peer mutation invalidates this receipt.
 * Arbitrary root and non-cooperating metadata writers are outside this model.
 */
#define MULTIOS_SHARED_BOOT_DIRECTORY "multios-capacity"
#define MULTIOS_SHARED_BOOT_FILE "boot-receipt"
struct multios_shared_boot {
    char boot_id[37], config_id[37], profile_sha256[65];
    char pool_name[128], pool_uuid[129], thin_name[128], thin_uuid[129];
    uint64_t pool_dev, thin_dev, metadata_dev, data_dev;
    uint64_t pool_bytes, metadata_bytes, chunk_sectors;
    uint64_t selected_mapped_blocks_at_boot, peer_mapped_blocks;
    uint32_t selected_id, peer_id;
};
int multios_shared_boot_from_cold(const struct multios_production_profile *,
    const struct multios_production_cold *, const struct multios_disk_report *,
    const struct multios_existing_result *, const char *,
    struct multios_shared_boot *, char *, size_t);
/* All production I/O stays on root-owned tmpfs. File is exclusive-create,
 * single-link 0444, never overwritten. Partial/failed files are retained and
 * rejected, never silently retried. The _at API borrows a pinned private 0700
 * tmpfs directory; it does not accept path overrides from a CLI/profile.
 */
int multios_shared_boot_publish_at(int, const struct multios_shared_boot *, char *, size_t);
int multios_shared_boot_read_at(int, const struct multios_production_profile *,
    const char *, struct multios_shared_boot *, char *, size_t);
int multios_shared_boot_publish(const struct multios_production_profile *,
    const struct multios_production_cold *, const struct multios_disk_report *,
    const struct multios_existing_result *, char *, size_t);
int multios_shared_current_boot(char [37], char *, size_t);
#endif
