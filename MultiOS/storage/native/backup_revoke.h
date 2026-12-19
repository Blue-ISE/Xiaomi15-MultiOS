/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_BACKUP_REVOKE_H
#define MULTIOS_BACKUP_REVOKE_H
#include "production_activation.h"
/* Specific independent-Backup writer, not a general mount/restore API.
 * Caller must own global maintenance exclusion and have obtained report from
 * the real full cold UFS auditor with this trusted installed profile. A report
 * supplied by an external request is not authority. Borrowed Backup FD stays
 * open and its status flags/offset must not change during the call.
 *
 * A bounded child privately mounts only that verified ext4 Backup, durably
 * revokes its existing current pairing, and normally unmounts. Journal replay
 * and the authority directory/lock are Backup writes. No formatting, repair,
 * clean seal, version publication, Thin/Metadata/Data writes or lazy/force
 * unmount. Parent mount namespace is unchanged. Timeout/failure grants nothing;
 * killed tasks in uninterruptible IO can outlive the deadline, so a timeout
 * cannot claim cleanup/unmount. Caller's full cold audit must run again after
 * success and BEFORE txn/DM; this adapter does not grant activation permission.
 */
int multios_backup_revoke(int,const struct multios_production_profile *,const struct multios_disk_report *,char *,size_t);
#endif
