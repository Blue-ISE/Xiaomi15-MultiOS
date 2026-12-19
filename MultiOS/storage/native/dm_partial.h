/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_DM_PARTIAL_H
#define MULTIOS_DM_PARTIAL_H
#include <stddef.h>
#include <stdint.h>
enum multios_dm_stage { MULTIOS_DM_INVALID=0,MULTIOS_DM_ABSENT,MULTIOS_DM_EMPTY,MULTIOS_DM_INACTIVE,
    MULTIOS_DM_ACTIVE,MULTIOS_DM_SUSPENDED,MULTIOS_DM_UPDATING,MULTIOS_DM_BUSY,MULTIOS_DM_FOREIGN,MULTIOS_DM_UNSTABLE };
struct multios_dm_view {
    uint64_t dev;
    uint32_t present,active,inactive,suspended,targets,open_count,event_nr;
    char name[128],uuid[129];
};
struct multios_dm_expected { char name[128],uuid[129]; };
struct multios_dm_decision { enum multios_dm_stage stage;uint32_t cleanup_candidate,preserve,startup_ready; };
/* Pure observation classification only. Names/UUID are not ownership proofs.
 * cleanup_candidate is NOT delete authority: private ownership evidence,
 * serialized control and kernel acceptance remain caller obligations.
 * Nonempty/busy/foreign/unstable objects are always preserved, never adopted. */
int multios_dm_partial(const struct multios_dm_view *,const struct multios_dm_view *,
    const struct multios_dm_expected *,struct multios_dm_decision *,char *,size_t);
const char *multios_dm_stage_name(enum multios_dm_stage);
#endif
