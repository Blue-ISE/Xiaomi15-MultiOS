/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_PRODUCTION_SLOT_H
#define MULTIOS_PRODUCTION_SLOT_H
/* The executable selects its slot at build time. There is no runtime path,
 * property or command-line override and the maintenance lock stays shared. */
#ifdef MULTIOS_PRODUCTION_SLOT_B
#define MULTIOS_PRODUCTION_SLOT "b"
#else
#define MULTIOS_PRODUCTION_SLOT "a"
#endif
#define MULTIOS_PRODUCTION_PROFILE_NAME "thin-" MULTIOS_PRODUCTION_SLOT ".profile"
#define MULTIOS_PRODUCTION_FSTAB_SEAL "thin-" MULTIOS_PRODUCTION_SLOT ".fstab.sha256"
#define MULTIOS_PRODUCTION_MAPPER_NAME "multios-data-" MULTIOS_PRODUCTION_SLOT
#define MULTIOS_PRODUCTION_READY_PROPERTY "vendor.multios." MULTIOS_PRODUCTION_SLOT ".ready"
#define MULTIOS_PRODUCTION_READY_COMMAND "multios-thin-ready-" MULTIOS_PRODUCTION_SLOT
#endif
