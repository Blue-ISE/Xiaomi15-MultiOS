/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_READY_NOTIFY_H
#define MULTIOS_READY_NOTIFY_H
#include <stddef.h>
/* Fixed vendor ready notification. Success requires Bionic v2 acknowledgement.
 * Failure may follow a delivered request; caller must fail the init exec gate.
 * This API has no runtime property/value or authorization override. */
int multios_ready_notify(char *why,size_t n);
#endif
