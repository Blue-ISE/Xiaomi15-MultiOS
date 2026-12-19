#!/system/bin/sh
# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

[ "$KSU" = true ] || abort '请使用 KernelSU 安装此模块'
[ "$(getprop ro.product.device)" = dada ] || abort '此模块仅用于 Xiaomi 15 dada'
[ -x /system/bin/service ] && [ -x /system/bin/timeout ] || abort '缺少 Android BootControl 调用工具'
touch "$MODPATH/skip_mount"
set_perm "$MODPATH/switchctl.sh" 0 0 0755
set_perm "$MODPATH/action.sh" 0 0 0755
ui_print 'OS4 A ↔ PixelOS B'
ui_print '安装后打开模块的「网页界面」切换系统。'
ui_print '安装过程不会切槽或重启。'
ui_print '两系统跨槽密码解锁已通过验证。'
