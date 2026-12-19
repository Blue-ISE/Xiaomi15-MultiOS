# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Patch two stock AOSP entry points without replacing their authentication.

This is an offline source transform. Moving an already enrolled B installation
to the offset namespace requires a separate credential migration or rebuild;
the transform does not recover or re-enroll existing hardware credentials.
"""

import hashlib


_CLEANUP = b'''    if (mark_cold_boot() && !is_running_gsi) {
        ALOGI("cold boot: clearing state");
        if (aidl_hw_device) {
            aidl_hw_device->deleteAllUsers();
        } else if (hw_device) {
            hw_device->deleteAllUsers([](const GatekeeperResponse&) {});
        }
    }
'''
_ADJUST = b'''Status GateKeeperProxy::adjust_userId(uint32_t userId, uint32_t* hw_userId) {
    static constexpr uint32_t kGsiOffset = 1000000;
    if (userId >= kGsiOffset) {
        return Status::fromExceptionCode(Status::EX_ILLEGAL_ARGUMENT);
    }

    if ((aidl_hw_device == nullptr) && (hw_device == nullptr)) {
        return Status::fromExceptionCode(Status::EX_ILLEGAL_STATE);
    }

    if (is_running_gsi) {
        *hw_userId = userId + kGsiOffset;
        return Status::ok();
    }
    *hw_userId = userId;
    return Status::ok();
}
'''


def isolate_gatekeeper_users(source: bytes, slot: str) -> bytes:
    if not isinstance(source, bytes) or b'\0' in source:
        raise ValueError('raw fixed upstream C++ bytes without NUL required')
    if slot not in ('a', 'b'):
        raise ValueError('explicit fixed installation slot required')
    if (source.count(b'void GateKeeperProxy::clear_state_if_needed() {') != 1 or
            source.count(_CLEANUP) != 1 or source.count(_ADJUST) != 1):
        raise ValueError('upstream GateKeeper cleanup or user-ID contract changed')
    result = source.replace(_CLEANUP, b'''    // MultiOS: a fresh data volume must preserve peer hardware credentials.
    mark_cold_boot();
''', 1)
    adjusted = _ADJUST.replace(
        b'    static constexpr uint32_t kGsiOffset = 1000000;\n',
        b'    static constexpr uint32_t kGsiOffset = 1000000;\n' +
        b'    static constexpr bool kMultiOSSlotB = ' +
        (b'true' if slot == 'b' else b'false') + b';\n', 1)
    adjusted = adjusted.replace(b'if (is_running_gsi)',
                               b'if (is_running_gsi || kMultiOSSlotB)', 1)
    result = result.replace(_ADJUST, adjusted, 1)
    if b'->deleteAllUsers(' in result:
        raise ValueError('an additional global GateKeeper cleanup remains')
    return result


def patch_shipped_gatekeeper(source: bytes, slot: str) -> bytes:
    """Apply the same policy to the two admitted V5 stock executables."""
    admitted = {
        'a': '8c3998fe94b6a98630c3d41b4646e8d0db9f6ea095f458172e54d7dcd92bba4d',
        'b': 'b65f20c929dd275812a277fa90bee035b41c7e530cb48e55733367c0375ef196',
    }
    if (not isinstance(source, bytes) or slot not in admitted or
            hashlib.sha256(source).hexdigest() != admitted[slot]):
        raise ValueError('exact admitted stock Gatekeeper and installation slot required')
    # These admitted ELF LOAD ranges have matching VA and file offsets.
    # 0x8acc: tbnz w8,#0,0x8a90 -> b 0x8a90. The marker open/close and
    # one-shot flag/epilogue remain. Neither HAL deleteAllUsers is reachable.
    if source[0x8acc:0x8ad0] != bytes.fromhex('28fe0737'):
        raise ValueError('coldboot branch contract changed')
    result = bytearray(source)
    result[0x8acc:0x8ad0] = bytes.fromhex('f1ffff17')
    if slot == 'b':
        # 0x8848: and w9,w0,#1 -> mov w9,#1, immediately stored to the
        # local namespace flag. All three existing adjust paths reuse it.
        if source[0x8848:0x884c] != bytes.fromhex('09000012'):
            raise ValueError('local namespace flag contract changed')
        result[0x8848:0x884c] = bytes.fromhex('29008052')
    return bytes(result)
