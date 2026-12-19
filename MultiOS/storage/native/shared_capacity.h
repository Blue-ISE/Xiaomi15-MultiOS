/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_SHARED_CAPACITY_H
#define MULTIOS_SHARED_CAPACITY_H
#include "../../recovery/native/thin_core.h"

/* Pure evaluator, NOT a collector, allocation lease, enforcement mechanism,
 * or a production reserve policy. Caller must obtain authenticated profile,
 * same-generation ID inventory and current live status under its ownership
 * boundary. Inputs are borrowed and immutable; output must not alias inputs.
 * No default reserve: its three components require separate runtime evidence.
 */
struct multios_shared_policy {
    uint64_t internal_bytes, inflight_bytes, granularity_bytes;
    uint64_t metadata_headroom_blocks, max_age_ns;
};
struct multios_shared_sample {
    char boot_id[37], pool_uuid[64], kernel_version[32];
    uint64_t observed_ns, fs_total_bytes, fs_available_bytes;
    uint64_t minimum_transaction;
    uint32_t ids[2], id_count, selected_id;
};
enum multios_shared_state {
    MULTIOS_SHARED_OK = 0, MULTIOS_SHARED_DATA_LOW = 1,
    MULTIOS_SHARED_METADATA_LOW = 2, MULTIOS_SHARED_INVALID = 3
};
struct multios_shared_capacity {
    uint64_t transaction, pool_total_bytes, pool_used_bytes, pool_free_bytes;
    /* cp3 status free already excludes min(total/10,8192) 4KiB blocks.
     * At status free==0 the actual physical free is only bounded [0,reserve]. */
    uint64_t metadata_total_bytes, metadata_status_used_bytes, metadata_status_free_bytes;
    uint64_t metadata_internal_reserve_bytes, metadata_headroom_bytes;
    uint64_t metadata_physical_free_lower_bound_bytes, metadata_physical_free_upper_bound_bytes;
    uint64_t reserve_bytes, fs_available_bytes;
    uint64_t observed_ns, report_upper_bound_bytes;
    enum multios_shared_state state;
};
/* A valid low-water observation returns 0 with zero report_upper_bound_bytes.
 * Invalid observations return -1, INVALID and a zero reporting budget.
 * Reported budget is an upper bound only: it does NOT grant writes or prove
 * GC/checkpoint/inflight coverage. No policy is published to F2FS here.
 */
int multios_shared_capacity_evaluate(const struct multios_thin_profile *,
    const struct multios_shared_policy *, const struct multios_shared_sample *,
    const char *status, const char *current_boot_id, uint64_t now_ns,
    struct multios_shared_capacity *, char *why, size_t why_size);
#endif
