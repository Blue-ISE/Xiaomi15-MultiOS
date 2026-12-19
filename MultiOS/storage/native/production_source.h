/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MULTIOS_PRODUCTION_SOURCE_H
#define MULTIOS_PRODUCTION_SOURCE_H
#include "production_activation.h"
/* Original fixed /dev/block + sysfs UFS enumeration and readonly DIRECT role
 * opening. No runtime path, mapping, maintenance or write authority. */
int multios_production_open_blocks(char *,size_t);
int multios_production_open_disk(int,const struct multios_production_profile *,struct multios_disk_report *,char *,size_t);
int multios_production_open_boot_disk(int,const struct multios_production_profile *,struct multios_disk_report *,char *,size_t);
int multios_production_open_role(int,uint64_t,uint64_t,uint32_t,char *,size_t);
#endif
