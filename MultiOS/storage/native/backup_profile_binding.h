/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_BACKUP_PROFILE_BINDING_H
#define MULTIOS_BACKUP_PROFILE_BINDING_H
#include <stddef.h>
/* Serialize only the existing trusted profile_read result. Caller selects a
 * profile FD authenticated by its installed manifest; root/mode/single-link
 * checks do not prove that provenance. Borrowed FD flags/offset stay unchanged.
 * Output is {deployment:{schema,pool_uuid,profile_sha256,disk,roles},tool_sha256}
 * with no current data-state/epoch/proof, live input or physical write grant.
 * GPT raw GUIDs use the GPT little-endian encoding -> canonical UUID strings.
 * Output shortage/error returns -1 and empties the output when size is nonzero.
 */
int multios_backup_profile_binding_fd(int,char *,size_t,char *,size_t);
#endif
