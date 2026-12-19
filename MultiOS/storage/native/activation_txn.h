/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_ACTIVATION_TXN_H
#define MULTIOS_ACTIVATION_TXN_H
#include "dm_partial.h"
#include <stddef.h>
#include <stdint.h>
enum { MULTIOS_TXN_ACTIVATE_A=1,MULTIOS_TXN_ACTIVATE_B=2,
    MULTIOS_TXN_ROLE_NONE=0,MULTIOS_TXN_POOL=1,MULTIOS_TXN_A=2 };
enum multios_txn_step { MULTIOS_TXN_PREFLIGHT=1,MULTIOS_TXN_POOL_INTENT,MULTIOS_TXN_POOL_CREATED,
    MULTIOS_TXN_POOL_LOAD_INTENT,MULTIOS_TXN_POOL_LOADED,MULTIOS_TXN_POOL_RESUME_INTENT,MULTIOS_TXN_POOL_RESUMED,
    MULTIOS_TXN_A_INTENT,MULTIOS_TXN_A_CREATED,MULTIOS_TXN_A_LOAD_INTENT,MULTIOS_TXN_A_LOADED,
    MULTIOS_TXN_A_RESUME_INTENT,MULTIOS_TXN_A_RESUMED,MULTIOS_TXN_VERIFIED,MULTIOS_TXN_ABORT };
struct multios_txn_expected { uint32_t operation;char config_id[37],profile_sha256[65]; };
struct multios_txn_event { uint32_t step,role;uint64_t dev;uint32_t event_nr,error; };
struct multios_txn_status { uint64_t seq;uint32_t step,next_step,ack_mask,intent_mask;uint64_t created_dev[2];uint32_t reopened,startup_ready; };
struct multios_txn_association { uint32_t association,cleanup_candidate,preserve,startup_ready; };
struct multios_txn;
/* Per-boot cooperating-helper journal only, not writer exclusion, a MAC, or
 * hardware certification. Expected config/profile comes from a trusted caller.
 * Production path is fixed /dev/multios-txn; no runtime path/environment input. */
int multios_txn_acquire(const struct multios_txn_expected *,struct multios_txn **,char *,size_t);
#ifdef MULTIOS_TXN_HOST_FIXTURE
/* Test-only parent on ordinary filesystem, current UID; never phone authority. */
int multios_txn_acquire_fixture(int,const struct multios_txn_expected *,struct multios_txn **,char *,size_t);
#endif
int multios_txn_advance(struct multios_txn *,const struct multios_txn_event *,char *,size_t);
int multios_txn_status(struct multios_txn *,struct multios_txn_status *,char *,size_t);
int multios_txn_identity(struct multios_txn *,uint32_t,char *,size_t,char *,size_t,char *,size_t);
/* Association values:0 absent/no intent,1 unacknowledged,2 ACK-associated,
 * 3 mismatch. Even ACK empty candidates remain preserved; never delete/start. */
int multios_txn_observe(struct multios_txn *,uint32_t,const struct multios_dm_view *,const struct multios_dm_view *,
    struct multios_txn_association *,char *,size_t);
/* No LOCK_UN: a fork child's close must not unlock the parent's description.
 * Inherited contexts cannot append; children must close before exec/work. */
void multios_txn_close(struct multios_txn *);
#endif
