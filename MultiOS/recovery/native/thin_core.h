/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_THIN_CORE_H
#define MULTIOS_THIN_CORE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct multios_thin_profile {
    char pool_name[64], pool_uuid[64], metadata[32], data[32];
    uint64_t metadata_bytes, data_bytes, low_water_blocks, sectors_a, sectors_b;
    uint32_t chunk_sectors, id_a, id_b;
};

struct multios_thin_status {
    char mode[32];
    uint64_t transaction, metadata_used, metadata_total, data_used, data_total;
    uint64_t data_free_bytes, metadata_free_bytes, metadata_low_water;
    bool needs_check, discard_passdown, error_if_no_space;
};

int multios_thin_parse_profile(const char *data, size_t size, struct multios_thin_profile *out,
                              char *why, size_t why_size);
int multios_thin_parse_status(const char *text, const struct multios_thin_profile *profile,
                             struct multios_thin_status *out, char *why, size_t why_size);
#endif
