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
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc != 2) return 64;
    const char *c = argv[1];
    struct multios_thin_profile p = {.pool_uuid="MULTIOS-CAPACITY-TEST", .metadata_bytes=64u<<20,
        .data_bytes=128u<<20, .low_water_blocks=8, .chunk_sectors=2048,
        .id_a=1, .id_b=2, .sectors_a=262144, .sectors_b=262144};
    struct multios_shared_policy policy = {.internal_bytes=4u<<20, .inflight_bytes=2u<<20,
        .granularity_bytes=2u<<20, .metadata_headroom_blocks=8192, .max_age_ns=1000};
    const char *boot="12345678-1234-1234-1234-123456789abc";
    struct multios_shared_sample s = {.boot_id="12345678-1234-1234-1234-123456789abc",
        .pool_uuid="MULTIOS-CAPACITY-TEST", .kernel_version="1.24.0-multios-cp3",
        .observed_ns=10000, .fs_total_bytes=128u<<20,
        .fs_available_bytes=100u<<20, .minimum_transaction=7, .ids={1,2}, .id_count=2, .selected_id=1};
    char status[256]="7 2000/16384 48/128 - rw no_discard_passdown error_if_no_space - 8";
    if (!strcmp(c,"fs-lower")) s.fs_available_bytes=3*4096;
    if (!strcmp(c,"rounding")) policy.internal_bytes=policy.inflight_bytes=policy.granularity_bytes=4096;
    if (!strcmp(c,"slot-b")) { s.selected_id=2; s.ids[0]=2; s.ids[1]=1; }
    if (!strcmp(c,"unknown-id")) s.ids[1]=3;
    if (!strcmp(c,"duplicate-id")) s.ids[1]=1;
    if (!strcmp(c,"missing-id")) s.id_count=1;
    if (!strcmp(c,"selected-id")) s.selected_id=3;
    if (!strcmp(c,"pool-identity")) s.pool_uuid[0]='x';
    if (!strcmp(c,"zero-reserve")) policy.internal_bytes=0;
    if (!strcmp(c,"reserve-too-large")) policy.internal_bytes=p.data_bytes;
    if (!strcmp(c,"reserve-overflow")) policy.internal_bytes=UINT64_MAX;
    if (!strcmp(c,"ro")) strcpy(status,"7 2000/16384 48/128 - ro no_discard_passdown error_if_no_space - 8");
    if (!strcmp(c,"fail")) strcpy(status,"Fail");
    if (!strcmp(c,"needs-check")) strcpy(status,"7 2000/16384 48/128 - rw no_discard_passdown error_if_no_space needs_check 8");
    if (!strcmp(c,"out-of-data")) strcpy(status,"7 2000/16384 128/128 - out_of_data_space no_discard_passdown error_if_no_space - 8");
    if (!strcmp(c,"query-failed")) status[0]=0;
    if (!strcmp(c,"used-over-total")) strcpy(status,"7 2000/16384 129/128 - rw no_discard_passdown error_if_no_space - 8");
    if (!strcmp(c,"wrong-chunk-unit")) p.chunk_sectors=128;
    if (!strcmp(c,"wrong-metadata-unit")) p.metadata_bytes=16384*512;
    if (!strcmp(c,"fs-over-total")) s.fs_available_bytes=s.fs_total_bytes+4096;
    if (!strcmp(c,"metadata-low")) strcpy(status,"7 8192/16384 48/128 - rw no_discard_passdown error_if_no_space - 8");
    if (!strcmp(c,"data-low")) strcpy(status,"7 2000/16384 120/128 - rw no_discard_passdown error_if_no_space - 8");
    if (!strcmp(c,"data-empty")) strcpy(status,"7 2000/16384 128/128 - rw no_discard_passdown error_if_no_space - 8");
    if (!strcmp(c,"expired")) s.observed_ns=8999;
    if (!strcmp(c,"future")) s.observed_ns=10001;
    if (!strcmp(c,"cross-boot")) s.boot_id[0]='2';
    if (!strcmp(c,"bad-boot")) s.boot_id[0]='z';
    if (!strcmp(c,"zero-ttl")) policy.max_age_ns=0;
    if (!strcmp(c,"transaction-regressed")) s.minimum_transaction=8;
    if (!strcmp(c,"allocated")) strcpy(status,"8 2001/16384 49/128 - rw no_discard_passdown error_if_no_space - 8");
    if (!strcmp(c,"trimmed")) strcpy(status,"9 2001/16384 47/128 - rw no_discard_passdown error_if_no_space - 8");
    if (!strcmp(c,"metadata-empty")) strcpy(status,"7 16384/16384 48/128 - rw no_discard_passdown error_if_no_space - 8");
    if (!strcmp(c,"metadata-impossible")) strcpy(status,"7 100/16384 48/128 - rw no_discard_passdown error_if_no_space - 8");
    if (!strcmp(c,"wrong-kernel")) strcpy(s.kernel_version,"1.24.0-multios-cp2");
    struct multios_shared_capacity out; char why[256];
    memset(&out, 0xff, sizeof(out));
    int rc=multios_shared_capacity_evaluate(&p,&policy,&s,status,boot,10000,&out,why,sizeof(why));
    printf("{\"rc\":%d,\"state\":%u,\"pool_free_bytes\":%"PRIu64",\"metadata_free_bytes\":%"PRIu64
        ",\"metadata_internal_reserve_bytes\":%"PRIu64",\"metadata_physical_free_lower_bound_bytes\":%"PRIu64
        ",\"metadata_physical_free_upper_bound_bytes\":%"PRIu64",\"report_upper_bound_bytes\":%"PRIu64"}\n",
        rc,(unsigned)out.state,out.pool_free_bytes,out.metadata_status_free_bytes,
        out.metadata_internal_reserve_bytes,out.metadata_physical_free_lower_bound_bytes,
        out.metadata_physical_free_upper_bound_bytes,out.report_upper_bound_bytes);
    return 0;
}
