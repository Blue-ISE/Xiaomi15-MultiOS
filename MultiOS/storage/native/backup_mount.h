/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_BACKUP_MOUNT_H
#define MULTIOS_BACKUP_MOUNT_H
#include "production_activation.h"
/* Trusted compiled maintenance callback, invoked only in a forked private
 * mount namespace after the exact independent Backup FD/ext4/root checks.
 * The caller continuously holds global maintenance and authenticated report;
 * this interface does not authenticate a report supplied by an external user.
 * root/authority FDs are borrowed; callback must close its own FS references
 * before returning. Child memory changes do not return to the parent.
 *
 * No callback/function/path is selected by profile or request. deadline_ms is
 * a programmatic 1000..120000ms bound, not the product ready time policy.
 * Callback failure, unmount failure or timeout grants no permission. Timeout
 * only kills and nonblock-reaps; D-state children may survive and retain the
 * inherited maintenance lock. No format/repair/lazy/force unmount is allowed.
 * Parent namespace, borrowed source FD/status/offset remain unchanged. Full
 * original cold audit must follow confirmed ordinary unmount before Thin work.
 */
typedef int (*multios_backup_mount_callback)(int,int,uint64_t,void *,char *,size_t);
int multios_backup_mount_run(int,const struct multios_production_profile *,const struct multios_disk_report *,
    multios_backup_mount_callback,void *,uint32_t,char *,size_t);
#endif
