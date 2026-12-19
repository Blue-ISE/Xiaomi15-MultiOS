#!/system/bin/sh
# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

PATH=/system/bin:/system/xbin
export PATH
MODDIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd) || exit 1
. "$MODDIR/lib/bootcontrol.sh"
case "${1:-}" in
    status) [ "$#" = 1 ] || exit 2; bc_status;;
    switch) shift; bc_switch "$@";;
    *) printf 'Usage: %s status | switch <a|b> <boot_id>\n' "$0" >&2; exit 2;;
esac
