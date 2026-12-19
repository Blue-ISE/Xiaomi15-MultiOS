/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_BACKUP_PAIRING_H
#define MULTIOS_BACKUP_PAIRING_H
#include <stddef.h>
#include <stdint.h>

struct multios_backup_pairing;
struct multios_backup_pairing_expected {
    char config_id[37],profile_sha256[65];
};
struct multios_backup_pairing_record {
    char epoch[37],version[35],metadata_sha256[65],proof_sha256[65];
    uint64_t metadata_bytes;
};
/* A single independent CURRENT seal, not another version store or device
 * writer. Caller must hold the global production maintenance lock and have
 * authenticated the mounted independent Backup role. Supply its dedicated
 * root-owned 0700 ext4 directory FD and actual expected block dev_t; this code
 * opens no device and mounts/creates no directories. The context keeps its
 * own stable pairing.lock flock until close; borrowed directory stays open.
 *
 * Absence means unknown/dirty. Every cooperating writable activation or
 * maintenance operation MUST successfully revoke before touching Thin data or
 * metadata. Publish only after a fresh cold physical export AND authenticated
 * version publication completed with the global lock continuously held. This
 * library cannot itself prove that caller obligation. No existing product
 * caller is automatically protected by linking/compiling this separate module.
 *
 * After revoke, prepare generates an epoch/proof before version publication;
 * put this exact capture token into the existing immutable backup manifest.
 * After that publisher returns its version, publish seals the SAME capture.
 * A fresh random epoch with generation=0 identifies each capture; proof hashes
 * the capture bytes with version zeroed, while the final record checksum also
 * binds the published version. Neither is a signature/current hardware proof. A
 * later restore must compare the independent current seal against the version;
 * never restore this authority file from an old backup. Arbitrary root writers,
 * filesystem rollback and storage which lies about fsync remain outside scope.
 * Failures preserve evidence; pending blocks reopening until external reviewed
 * reconciliation. Failed mutation poisons its context, granting no permission.
 */
int multios_backup_pairing_open_at(int,uint64_t,const struct multios_backup_pairing_expected *,
    struct multios_backup_pairing **,char *,size_t);
int multios_backup_pairing_read(struct multios_backup_pairing *,struct multios_backup_pairing_record *,int *,char *,size_t);
int multios_backup_pairing_revoke(struct multios_backup_pairing *,char *,size_t);
/* prepare makes no persistent clean state; returned version is empty. */
int multios_backup_pairing_prepare(struct multios_backup_pairing *,uint64_t,const char *,
    struct multios_backup_pairing_record *,char *,size_t);
int multios_backup_pairing_publish(struct multios_backup_pairing *,const char *,const struct multios_backup_pairing_record *,
    struct multios_backup_pairing_record *,char *,size_t);
void multios_backup_pairing_close(struct multios_backup_pairing *);
#ifdef MULTIOS_PAIRING_HOST_FIXTURE
/* Ordinary-file tests only; not defined or exported in product builds. */
int multios_backup_pairing_open_fixture(int,const struct multios_backup_pairing_expected *,
    struct multios_backup_pairing **,char *,size_t);
#endif
#endif
