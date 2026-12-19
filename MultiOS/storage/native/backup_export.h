/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_BACKUP_EXPORT_H
#define MULTIOS_BACKUP_EXPORT_H
#include "production_activation.h"

#define MULTIOS_BACKUP_EXPORT_NAME "metadata-export.pending"
struct multios_backup_export {
    int metadata_fd,maintenance_fd;
    uint64_t bytes;
    struct multios_disk_report disk;
    struct multios_production_cold cold;
};
/* Recovery maintenance adapter, never an activation/restore or publication
 * authority. The caller supplies independently trusted installed profile data
 * and borrowed readonly DIRECT whole-UFS/metadata FDs, plus a pinned tool FD.
 * A new ordinary file is created only in a private tmpfs staging directory.
 * Before the cold checker and again before copying, live fstatvfs/MemAvailable
 * must each cover metadata bytes + 2MiB buffers + 256MiB minimum headroom.
 * Query failure/overflow refuses. These observations do not reserve memory
 * or guarantee against concurrent allocations, reclaim or cgroup OOM.
 * Existing names and failed partial exports are preserved. No block writes,
 * mounts, repairs, generation fabrication or Backup role writes occur here.
 *
 * Success retains the cooperating maintenance lock and readonly staged FD in
 * out. Keep this context alive through the separate authenticated data-state
 * binding/Backup publisher, then close it. This lock does not exclude arbitrary
 * privileged writers. It does not prove a crash-surviving data generation.
 * Source descriptors/status flags must stay stable until this call returns.
 * Unknown data generation must continue to prevent version publication.
 */
int multios_backup_export_begin(int,int,int,const struct multios_production_profile *,int,
    struct multios_backup_export *,char *,size_t);
void multios_backup_export_close(struct multios_backup_export *);
struct multios_backup_worker_spec;
/* Dedicated single-thread maintenance caller, no CLI/service/restore writer.
 * profile FD and capsule/library pins require independent installed-manifest
 * authentication. Worker spec's profile/metadata/tool/maintenance fields are
 * ignored and replaced with this call's original profile/tool and LIVE export
 * context; capsule/library/pins stay borrowed and must remain stable.
 *
 * Same maintenance lease spans export, private mount/exec/publication/ordinary
 * unmount and both physical/export cold checks plus complete UFS post-audit.
 * Returns success only after all match. Failure may leave named ordinary
 * versions/seal or pending evidence; never retries/deletes/rolls back, and
 * never grants activation, block restore, installation or ready permission.
 * All project writers must independently revoke before Thin writes. These
 * cooperating-process checks cannot exclude arbitrary privileged writers.
 */
int multios_backup_publish_cold(int,int,int,int,int,int,const struct multios_backup_worker_spec *,
    uint32_t,char *,size_t);
#endif
