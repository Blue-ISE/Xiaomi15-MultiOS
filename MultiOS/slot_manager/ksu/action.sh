#!/system/bin/sh
# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

MODDIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd) || exit 1
sh "$MODDIR/switchctl.sh" status || exit 1
printf '\n请返回模块列表，打开「网页界面」，确认目标系统后切换。\n'
