# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

# Android BootControl AIDL v1; transaction order is pinned in third_party/.
# No block device, GPT, misc, Thin metadata, or image writer lives here.
BC_STATE=${BC_STATE:-/data/adb/multios-switch}
BC_LOCK=${BC_LOCK:-/dev/.multios-switch-lock}
BC_BLOCKED_DIR=${BC_BLOCKED_DIR:-${MODDIR:-/data/adb/modules/multios_switch}/blocked-targets}

bc_error() { printf '%s\n' "$*" >&2; return 1; }
bc_boot_id() { cat /proc/sys/kernel/random/boot_id; }
bc_service() {
    case "$#" in
        1) /system/bin/timeout 5 /system/bin/service call android.hardware.boot.IBootControl/default "$1";;
        2) /system/bin/timeout 5 /system/bin/service call android.hardware.boot.IBootControl/default "$1" i32 "$2";;
        *) return 2;;
    esac
}
bc_sync() { sync; }
bc_reboot() { /system/bin/reboot; }

# service returns exit 0 even for some Binder errors. Accept a successful,
# exactly one-int Parcel and require the caller to check its allowed range.
bc_int() {
    bc_raw=$(bc_service "$@" 2>&1) || { bc_error "BootControl 服务调用失败：$bc_raw"; return 1; }
    bc_words=$(printf '%s\n' "$bc_raw" | sed -n "s/^Result: Parcel([[:space:]]*\([0-9a-f]\{8\}\) \([0-9a-f]\{8\}\)[[:space:]]*'[^']*')[[:space:]]*$/\1 \2/p")
    case "$bc_words" in
        "00000000 "????????) printf '%d\n' "$((0x${bc_words#* }))";;
        *) bc_error "BootControl 返回异常：$bc_raw";;
    esac
}

bc_set_active() {
    bc_raw=$(bc_service 9 "$1" 2>&1) || { bc_error "切槽调用失败：$bc_raw"; return 1; }
    bc_exception=$(printf '%s\n' "$bc_raw" | sed -n "s/^Result: Parcel([[:space:]]*\([0-9a-f]\{8\}\)[[:space:]]*'[^']*')[[:space:]]*$/\1/p")
    [ "$bc_exception" = 00000000 ] || { bc_error "切槽服务拒绝：$bc_raw"; return 1; }
}

bc_load() {
    [ "$(id -u)" = 0 ] || { bc_error '需要 KernelSU Root 权限'; return 1; }
    [ "$(getprop ro.product.device)" = dada ] || { bc_error '此模块仅用于当前 Xiaomi 15 dada 双系统'; return 1; }
    [ "$(getprop sys.boot_completed)" = 1 ] || { bc_error '系统尚未完成启动'; return 1; }
    BC_CURRENT=$(getprop ro.boot.slot_suffix)
    case "$BC_CURRENT" in
        _a) BC_CURRENT=a; BC_INDEX=0; BC_TARGET=b; BC_TARGET_INDEX=1;;
        _b) BC_CURRENT=b; BC_INDEX=1; BC_TARGET=a; BC_TARGET_INDEX=0;;
        *) bc_error '当前启动槽无法识别'; return 1;;
    esac
    [ "$(getprop "vendor.multios.$BC_CURRENT.ready")" = 1 ] || { bc_error '当前 Thin data 尚未就绪'; return 1; }
    [ "$(getprop ro.crypto.state)" = encrypted ] && [ "$(getprop ro.crypto.type)" = file ] || {
        bc_error '当前 data 加密状态异常'; return 1;
    }
    bc_version=$(bc_int 16777215) || return 1
    [ "$bc_version" = 1 ] || { bc_error 'BootControl AIDL 版本尚未适配'; return 1; }
    bc_slots=$(bc_int 3) || return 1
    [ "$bc_slots" = 2 ] || { bc_error 'BootControl 槽位数量异常'; return 1; }
    bc_current=$(bc_int 2) || return 1
    [ "$bc_current" = "$BC_INDEX" ] || { bc_error '启动槽与 BootControl 不一致'; return 1; }
    bc_active=$(bc_int 1) || return 1
    [ "$bc_active" = "$BC_INDEX" ] || { bc_error '已有待重启的槽位变更，请先处理'; return 1; }
    bc_merge=$(bc_int 4) || return 1
    [ "$bc_merge" = 0 ] || { bc_error 'OTA 快照状态非 NONE，暂停切换'; return 1; }
    bc_bootable=$(bc_int 6 "$BC_TARGET_INDEX") || return 1
    [ "$bc_bootable" = 1 ] || { bc_error '目标槽被标为不可启动'; return 1; }
    BC_BOOT_ID=$(bc_boot_id) || return 1
    printf '%s\n' "$BC_BOOT_ID" | grep -Eq '^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$' || {
        bc_error '启动会话标识无效'; return 1;
    }
}

bc_status() {
    bc_load || return 1
    printf 'current=%s\ntarget=%s\nboot_id=%s\nready=1\n' "$BC_CURRENT" "$BC_TARGET" "$BC_BOOT_ID"
    if [ -e "$BC_BLOCKED_DIR/$BC_TARGET" ]; then
        printf 'switchable=0\nblocked_reason=%s\n' "$(cat "$BC_BLOCKED_DIR/$BC_TARGET" 2>/dev/null)"
    else
        printf 'switchable=1\n'
    fi
}

bc_event() {
    printf '%s boot=%s current=%s target=%s %s\n' "$(date -u '+%Y-%m-%dT%H:%M:%SZ')" \
        "$BC_BOOT_ID" "$BC_CURRENT" "$BC_TARGET" "$1" >> "$BC_STATE/switch.log"
}

bc_switch() (
    case "${1:-}" in a|b) ;; *) bc_error '目标系统无效'; exit 1;; esac
    [ "$#" = 2 ] || { bc_error '切换参数不完整'; exit 1; }
    umask 077
    mkdir "$BC_LOCK" 2>/dev/null || { bc_error '已有切换操作进行中'; exit 1; }
    trap 'rmdir "$BC_LOCK" 2>/dev/null' EXIT
    trap 'exit 1' HUP INT TERM
    bc_load || exit 1
    [ "$1" = "$BC_TARGET" ] || { bc_error '只能切换到另一套系统'; exit 1; }
    [ "$2" = "$BC_BOOT_ID" ] || { bc_error '启动会话已改变，请刷新页面'; exit 1; }
    if [ -e "$BC_BLOCKED_DIR/$BC_TARGET" ]; then
        bc_error "目标系统暂停切换：$(cat "$BC_BLOCKED_DIR/$BC_TARGET" 2>/dev/null)"
        exit 1
    fi
    mkdir -p "$BC_STATE" || exit 1
    bc_event requested || exit 1
    bc_set_active "$BC_TARGET_INDEX" || { bc_event set_failed; exit 1; }
    bc_after=$(bc_int 1) || { bc_event readback_failed; exit 1; }
    [ "$bc_after" = "$BC_TARGET_INDEX" ] || { bc_event readback_mismatch; bc_error '切槽读回不一致，未请求重启'; exit 1; }
    bc_event selected || exit 1
    bc_sync || { bc_error '同步未成功，未请求重启'; exit 1; }
    printf '已选择 %s，正在重启。\n' "$BC_TARGET"
    bc_reboot || { bc_event reboot_failed; bc_error '重启请求失败，目标槽已选定'; exit 1; }
)
