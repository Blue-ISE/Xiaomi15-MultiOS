/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_TXN_HASH_H
#define MULTIOS_TXN_HASH_H
#include <stddef.h>
void multios_txn_sha256(const void *,size_t,unsigned char [32]);
#endif
