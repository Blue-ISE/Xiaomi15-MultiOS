/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_EFFECTIVE_FSTAB_H
#define MULTIOS_EFFECTIVE_FSTAB_H
#include <stddef.h>
#include <stdint.h>

/* Retained read-only observations, not a lease against later root/mount changes. */
struct multios_effective_fstab;
struct multios_effective_fstab_report {
    char sha256[65];
    uint64_t bytes, mount_id, namespace_dev, namespace_ino;
    /* Mountinfo tokens remain escaped, including whitespace in source names. */
    char mountpoint[4096], mount_root[4096], mount_source[4096], filesystem[64];
};
int multios_effective_fstab_open(struct multios_effective_fstab **,
    struct multios_effective_fstab_report *,char *,size_t);
/* Repeat the same observation and require the original file/seal/view identity.
 * This remains two observations, never a lease against later privileged edits. */
int multios_effective_fstab_recheck(struct multios_effective_fstab *,char *,size_t);
void multios_effective_fstab_close(struct multios_effective_fstab *);

#ifdef MULTIOS_EFFECTIVE_FSTAB_HOST_FIXTURE
/* Test-only trusted tree; still requires real procfs, NSFS and statx evidence. */
int multios_effective_fstab_open_fixture(int,int,const char *,struct multios_effective_fstab **,
    struct multios_effective_fstab_report *,char *,size_t);
int multios_effective_fstab_source_fd(const struct multios_effective_fstab *);
#endif
#endif
