/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "shared_capacity.h"
#include "production_activation.h"
#include <stdio.h>
#include <string.h>

static int bad(struct multios_shared_capacity *out, char *why, size_t n, const char *text)
{
    memset(out, 0, sizeof(*out));
    out->state = MULTIOS_SHARED_INVALID;
    if (why && n) snprintf(why, n, "%s", text);
    return -1;
}

static int boot_uuid(const char *s)
{
    if (!s) return 0;
    unsigned nonzero = 0;
    for (unsigned i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-') return 0;
        } else {
            if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return 0;
            nonzero |= s[i] != '0';
        }
    }
    return s[36] == 0 && nonzero != 0;
}

static int reserve_add(uint64_t *sum, uint64_t value, uint64_t chunk)
{
    if (!value || value > UINT64_MAX - (chunk - 1)) return -1;
    uint64_t rounded = ((value + chunk - 1) / chunk) * chunk;
    if (*sum > UINT64_MAX - rounded) return -1;
    *sum += rounded;
    return 0;
}

int multios_shared_capacity_evaluate(const struct multios_thin_profile *p,
    const struct multios_shared_policy *policy, const struct multios_shared_sample *s,
    const char *status, const char *current_boot_id, uint64_t now_ns,
    struct multios_shared_capacity *out, char *why, size_t n)
{
    if (!out) return -1;
    memset(out, 0, sizeof(*out)); out->state = MULTIOS_SHARED_INVALID;
    if (!p || !policy || !s || !status || !boot_uuid(current_boot_id) ||
        !boot_uuid(s->boot_id) || strcmp(s->boot_id, current_boot_id) ||
        !memchr(s->kernel_version, 0, sizeof(s->kernel_version)) ||
        strcmp(s->kernel_version, MULTIOS_CAPACITY_KERNEL_VERSION) ||
        !policy->max_age_ns || now_ns < s->observed_ns ||
        now_ns - s->observed_ns > policy->max_age_ns)
        return bad(out, why, n, "missing, future, cross-boot or expired capacity observation");
    uint64_t chunk = (uint64_t)p->chunk_sectors * 512;
    if (p->chunk_sectors < 128 || p->chunk_sectors % 128 || !p->data_bytes ||
        p->data_bytes % chunk || !p->metadata_bytes || p->metadata_bytes % 4096 ||
        p->metadata_bytes > (UINT64_C(16) << 30) ||
        p->sectors_a != p->data_bytes / 512 || p->sectors_b != p->sectors_a ||
        !p->id_a || !p->id_b || p->id_a == p->id_b || p->id_a > 0xffffff || p->id_b > 0xffffff ||
        !memchr(p->pool_uuid, 0, sizeof(p->pool_uuid)) || !p->pool_uuid[0] ||
        !memchr(s->pool_uuid, 0, sizeof(s->pool_uuid)) || strcmp(s->pool_uuid, p->pool_uuid) ||
        s->id_count != 2 || s->ids[0] == s->ids[1] ||
        !((s->ids[0] == p->id_a && s->ids[1] == p->id_b) ||
          (s->ids[1] == p->id_a && s->ids[0] == p->id_b)) ||
        (s->selected_id != p->id_a && s->selected_id != p->id_b) ||
        !s->fs_total_bytes || s->fs_total_bytes > p->data_bytes ||
        s->fs_available_bytes > s->fs_total_bytes || s->fs_total_bytes % 4096 ||
        s->fs_available_bytes % 4096)
        return bad(out, why, n, "shared geometry, filesystem or admitted identity differs");
    uint64_t reserve = 0;
    if (reserve_add(&reserve, policy->internal_bytes, chunk) ||
        reserve_add(&reserve, policy->inflight_bytes, chunk) ||
        reserve_add(&reserve, policy->granularity_bytes, chunk) || reserve >= p->data_bytes ||
        !policy->metadata_headroom_blocks || policy->metadata_headroom_blocks >= p->metadata_bytes / 4096)
        return bad(out, why, n, "explicit bounded data and metadata reserve required");
    struct multios_thin_status st;
    if (multios_thin_parse_status(status, p, &st, why, n))
        return bad(out, why, n, "live Pool query failed or counter geometry differs");
    uint64_t internal = st.metadata_total / 10;
    if (internal > MULTIOS_PRODUCTION_METADATA_RESERVE_BLOCKS_MAX)
        internal = MULTIOS_PRODUCTION_METADATA_RESERVE_BLOCKS_MAX;
    if (strcmp(st.mode, "rw") || st.needs_check || st.transaction < s->minimum_transaction ||
        st.metadata_total != p->metadata_bytes / 4096 ||
        st.metadata_total - st.metadata_used > st.metadata_total - internal)
        return bad(out, why, n, "Pool unhealthy or transaction regressed");
    out->transaction = st.transaction;
    out->pool_total_bytes = p->data_bytes;
    out->pool_free_bytes = st.data_free_bytes;
    out->pool_used_bytes = p->data_bytes - st.data_free_bytes;
    out->metadata_total_bytes = p->metadata_bytes;
    out->metadata_status_free_bytes = st.metadata_free_bytes;
    out->metadata_status_used_bytes = p->metadata_bytes - st.metadata_free_bytes;
    out->reserve_bytes = reserve;
    out->metadata_internal_reserve_bytes = internal * 4096;
    out->metadata_headroom_bytes = policy->metadata_headroom_blocks * 4096;
    out->metadata_physical_free_upper_bound_bytes = st.metadata_free_bytes + internal * 4096;
    out->metadata_physical_free_lower_bound_bytes = st.metadata_free_bytes ?
        out->metadata_physical_free_upper_bound_bytes : 0;
    out->fs_available_bytes = s->fs_available_bytes;
    out->observed_ns = s->observed_ns;
    out->state = MULTIOS_SHARED_OK;
    if (st.metadata_free_bytes <= out->metadata_headroom_bytes)
        out->state = MULTIOS_SHARED_METADATA_LOW;
    else if (st.data_free_bytes <= reserve)
        out->state = MULTIOS_SHARED_DATA_LOW;
    else {
        uint64_t budget = st.data_free_bytes - reserve;
        out->report_upper_bound_bytes = budget < s->fs_available_bytes ? budget : s->fs_available_bytes;
    }
    if (why && n) snprintf(why, n, "validated observation upper bound; allocation enforcement separate");
    return 0;
}
