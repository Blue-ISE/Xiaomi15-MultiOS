/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_PRODUCTION_ACTIVATION_H
#define MULTIOS_PRODUCTION_ACTIVATION_H
#include "existing_activation.h"
#include "production_slot.h"
#ifdef MULTIOS_PRODUCTION_VENDOR
#define MULTIOS_PRODUCTION_ROOT "/vendor"
#ifdef MULTIOS_PRODUCTION_FIRST_INSTALL
#define MULTIOS_PRODUCTION_COMMAND "multios-thin-first-install-" MULTIOS_PRODUCTION_SLOT
#else
#define MULTIOS_PRODUCTION_COMMAND "multios-thin-activate-" MULTIOS_PRODUCTION_SLOT
#endif
#else
#ifdef MULTIOS_PRODUCTION_FIRST_INSTALL
#error "first-install entry requires the fixed Android vendor caller"
#endif
#define MULTIOS_PRODUCTION_ROOT "/system"
#define MULTIOS_PRODUCTION_COMMAND "multios-thin-activate"
#endif
#define MULTIOS_PRODUCTION_PROFILE MULTIOS_PRODUCTION_ROOT "/etc/multios/" MULTIOS_PRODUCTION_PROFILE_NAME
#define MULTIOS_PRODUCTION_TOOL MULTIOS_PRODUCTION_ROOT "/bin/multios-pdata-tools"
#define MULTIOS_PRODUCTION_NODE "/dev/block/mapper/" MULTIOS_PRODUCTION_MAPPER_NAME
#define MULTIOS_CAPACITY_KERNEL_VERSION "1.24.0-multios-cp3"
/* Matched by P16-0004; the runtime marker rejects kernels with the old cap. */
#define MULTIOS_PRODUCTION_METADATA_RESERVE_BLOCKS_MAX UINT64_C(8192)
/* Local trusted-build capability binding only, not proof of seed provenance,
 * maintenance isolation, complete capacity protection or boot authenticity.
 * The fixed entry opens the builtin dm_thin_pool MODULE_VERSION attribute.
 * The borrowed-FD variant requires readonly root-owned readonly sysfs data;
 * it never changes the FD offset or accepts a regular-file substitute. */
int multios_production_kernel_capacity(char *,size_t);
int multios_production_kernel_capacity_fd(int,char *,size_t);
/* One XML record per logical chunk is the worst reachable fragmentation.
 * Deployment must choose LV/chunk geometry within the complete cold budget. */
#define MULTIOS_PRODUCTION_MAPPING_RECORDS_MAX UINT64_C(2000000)
struct multios_production_profile {
    struct multios_disk_expect disk;
    struct multios_thin_profile thin;
    struct multios_txn_expected transaction;
    char tool_sha256[65];
};
struct multios_production_cold {
    uint64_t transaction,mapped_blocks,mapping_records,time;
    /* Total counters above cover the whole pool; selected counters below
     * distinguish the booted slot from its cold peer for first installation. */
    uint64_t selected_mapped_blocks,selected_mapping_records;
};
/* Strict single-A text contract; no device numbers, runtime paths, ready,
 * initialization or authorization switches. Parsing alone grants no authority.
 * profile_read additionally requires a root-owned 0444 single-link regular FD.
 * Deployment must install the profile from its independently trusted manifest;
 * never manufacture its GUID/geometry from the same live observation. */
int multios_production_profile_parse(const char *,size_t,struct multios_production_profile *,char *,size_t);
int multios_production_profile_read(int,struct multios_production_profile *,char *,size_t);
/* Real same-FD upstream thin_check, full thin_dump and recorded geometry, each
 * executed from the pinned executable FD. Accepts regular metadata only for
 * host contract tests; the product caller separately requires verified UFS FDs.
 * Neither a cold result nor this interface is a lease/activation permission. */
int multios_production_cold_check(int,int,const struct multios_production_profile *,
    struct multios_production_cold *,char *,size_t);
/* Project maintenance participants acquire this lock before touching any role.
 * This is cooperating-process exclusion, not a lease against arbitrary root.
 * Returned lock FD stays open through cold inspection, DM load and publication. */
int multios_production_maintenance(char *,size_t);
int multios_production_maintenance_at(int,char *,size_t);
/* Real sysfs relation checks: Metadata/Data -> Pool -> A, independent Backup.
 * No fabricated reports/booleans are consumed as holder authority. */
int multios_production_holders(const struct multios_disk_report *,const struct multios_existing_result *,char *,size_t);
/* Observes ueventd's fixed multios-data-a symlink beneath a pinned root tmpfs
 * mapper directory. Existing matching entries are reused; nothing is created. */
int multios_production_publish_at(int,uint64_t,char *,size_t);
#endif
