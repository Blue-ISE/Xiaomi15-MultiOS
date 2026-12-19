/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_BACKUP_INSTALLATION_H
#define MULTIOS_BACKUP_INSTALLATION_H
#include "backup_worker.h"
struct multios_backup_installation;
/* Fixed /-rooted, compiled installation pins only; no request path or digest.
 * Without an explicitly generated build header this always refuses. Trusted
 * execution image/caller, stable installed root/linker namespace and exclusive
 * cooperation of installers remain external requirements, not FD proof.
 * Keep this context and its borrowed FDs stable through the whole maintenance
 * operation. It supplies no maintenance lock, UFS/mount/restore or ready grant.
 * Call only from its creator process; no concurrent close/use or new threads.
 */
int multios_backup_installation_open(struct multios_backup_installation **,char *,size_t);
int multios_backup_installation_recheck(struct multios_backup_installation *,char *,size_t);
/* Borrowed profile/tool/capsule/library FDs + compiled code SHA. Metadata and
 * maintenance stay -1 for the live cold export caller to supply separately.
 * Returns them only after rechecking every fixed path and dependency pin.
 */
int multios_backup_installation_get_worker(struct multios_backup_installation *,
    struct multios_backup_worker_spec *,char *,size_t);
void multios_backup_installation_close(struct multios_backup_installation *);
#endif
