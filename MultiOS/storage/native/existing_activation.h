/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_EXISTING_ACTIVATION_H
#define MULTIOS_EXISTING_ACTIVATION_H
#include "activation_txn.h"
#include "disk_identity.h"
#include "../../recovery/native/thin_core.h"

struct multios_existing_object { char name[128],uuid[129]; uint64_t dev; };
struct multios_existing_result {
    struct multios_existing_object objects[2]; /* Pool, then LV A */
    uint32_t last_step,failure_errno,mappings_verified,startup_ready;
};

/* Activate an EXISTING on-disk Pool and ID A only. Never initializes metadata,
 * creates thin IDs, adopts existing DM objects, removes objects, or mounts data.
 *
 * Caller owns deployment authentication and must hold verified UFS FDs, a
 * successful stable P22/GPT/cold thin_check result for exactly expected/report,
 * maintenance exclusion, and the FD-to-DM-holder handoff across this call.
 * expected is independent trusted permanent input (identity.dev must be zero);
 * report is its current successful reader result. These structs and the
 * cooperating transaction are NOT authorization, a kernel lease, or protection
 * against unrelated privileged writers. Keep them immutable during the call.
 * dm_fd must be a pinned, validated writable device-mapper control FD; caller
 * retains it and the fresh transaction. No production CLI is exposed here.
 * Profile path/name/UUID strings are intentionally unused: no paths are opened,
 * all device numbers come from report, and DM identity comes from txn. Inputs
 * and the output/why buffers must not overlap; overlap is refused unchanged.
 *
 * Failure preserves all objects. CREATE receipts are returned before journal
 * acknowledgement, including on journal failure. Malformed kernel replies can
 * leave an unacknowledged object: preserve and investigate, never infer absence.
 * Success verifies mappings only; startup_ready is always zero and grants no
 * mount/startup authority. Caller must provide capacity/FBE/ready gates.
 */
int multios_existing_activate(int,struct multios_txn *,const struct multios_thin_profile *,
    const struct multios_disk_expect *,const struct multios_disk_report *,
    struct multios_existing_result *,char *,size_t);
#endif
