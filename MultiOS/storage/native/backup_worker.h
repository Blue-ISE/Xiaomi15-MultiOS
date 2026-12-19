/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_BACKUP_WORKER_H
#define MULTIOS_BACKUP_WORKER_H
#include "backup_mount.h"
struct multios_backup_worker_spec {
    int profile_fd,metadata_fd,tool_fd,capsule_fd,library_fd,maintenance_fd;
    const char *capsule_sha256,*library_sha256;
};
/* File integrity against an already trusted pin; does not authenticate its
 * source or the caller's execution environment. Borrows FD without mutation. */
int multios_backup_pin_file(int fd,const char *expected,int executable);
/* Explicit maintenance-only selection, no service/CLI or block restore.
 * p must be the unchanged result of the authenticated installed profile_read;
 * r and metadata/maintenance must come from the still-live backup_export_begin
 * context. Caller keeps that context, source FDs and trusted pin strings stable
 * throughout this operation, then performs the original complete cold audit.
 * Call only from a dedicated single-thread native process; an observed task
 * count is checked, and caller must not create threads until return. This is
 * not an API for forking a live GUI or interpreter runtime.
 * Capsule/library expected SHA must come from an independently authenticated
 * installation manifest; accepting request paths/digests is not authentication.
 *
 * Uses the original mount supervisor, then a fixed native fork/fexecve callback
 * and a NEW interpreter. No Python callback after fork. Inherited maintenance
 * reaches worker and checker descendants; timeout fails without promising that
 * D-state descendants or their locks are already gone. Successful ordinary
 * unmount/publication does not grant activation, restore or installation rights.
 * Borrowed parent FD flags/offsets and namespace stay unchanged.
 */
int multios_backup_worker_run(int,const struct multios_production_profile *,const struct multios_disk_report *,
    const struct multios_backup_worker_spec *,uint32_t,char *,size_t);
#endif
