/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_READY_WAIT_H
#define MULTIOS_READY_WAIT_H
/* Library only. Caller supplies a trusted fixed executable/provider, policy and
 * privilege boundary. No partition I/O, property writes or reboot operations. */
struct multios_ready_options {
    const char *program;
    char *const *argv;
    char *const *env;
    unsigned timeout_ms;
    unsigned query_timeout_ms;
    int error_fd;
};
enum multios_ready_result {
    MULTIOS_READY=0, MULTIOS_READY_TIMEOUT=1,
    MULTIOS_READY_READER_ERROR=2, MULTIOS_READY_SYSTEM_ERROR=3
};
int multios_ready_wait(const struct multios_ready_options *options, unsigned *elapsed_ms);
#endif
