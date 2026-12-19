# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Source admission for the existing AOSP GateKeeperProxy, not an auth bypass."""
import unittest
from pathlib import Path

from MultiOS.deployment.gatekeeper_isolation_policy import (
    isolate_gatekeeper_users, patch_shipped_gatekeeper,
)


CLEAR = b'''void GateKeeperProxy::clear_state_if_needed() {
    if (clear_state_if_needed_done) {
        return;
    }

    if (mark_cold_boot() && !is_running_gsi) {
        ALOGI("cold boot: clearing state");
        if (aidl_hw_device) {
            aidl_hw_device->deleteAllUsers();
        } else if (hw_device) {
            hw_device->deleteAllUsers([](const GatekeeperResponse&) {});
        }
    }

    clear_state_if_needed_done = true;
}
'''
ADJUST = b'''Status GateKeeperProxy::adjust_userId(uint32_t userId, uint32_t* hw_userId) {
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
TAIL = b'''// Unrelated credential operations must retain their authentication.
auto result = aidl_hw_device->verify(hw_userId, challenge, curPwdHandle, enteredPwd, &rsp);
if (!result.isOk()) { return GK_ERROR; }
aidl_hw_device->deleteUser(hw_userId);
'''
SOURCE = b'// fixed upstream\n' + CLEAR + b'\n' + ADJUST + TAIL


class GatekeeperIsolationPolicyTest(unittest.TestCase):
    def test_no_installation_can_clear_all_peer_users(self):
        fixed = isolate_gatekeeper_users(SOURCE, 'a')
        self.assertNotIn(b'->deleteAllUsers(', fixed)
        self.assertIn(b'    mark_cold_boot();', fixed)
        self.assertIn(b'    clear_state_if_needed_done = true;', fixed)

    def test_reuses_upstream_offset_only_for_b_or_existing_gsi(self):
        for slot, flag in [('a', b'false'), ('b', b'true')]:
            fixed = isolate_gatekeeper_users(SOURCE, slot)
            self.assertIn(b'if (is_running_gsi || kMultiOSSlotB)', fixed)
            self.assertIn(b'kMultiOSSlotB = ' + flag + b';', fixed)
            self.assertIn(b'*hw_userId = userId + kGsiOffset;', fixed)
            self.assertIn(b'*hw_userId = userId;', fixed)
            self.assertIn(b'if (userId >= kGsiOffset)', fixed)
            self.assertNotIn(b'GetProperty', fixed)

    def test_preserves_verification_and_targeted_user_deletion(self):
        self.assertTrue(isolate_gatekeeper_users(SOURCE, 'b').endswith(TAIL))

    def test_rejects_changed_cleanup_or_uid_contract(self):
        for source in (SOURCE + CLEAR, SOURCE.replace(b'1000000', b'2000000'),
                       SOURCE.replace(b'if (is_running_gsi)', b'if (other)'),
                       SOURCE.replace(b'->deleteAllUsers();', b'->deleteAllUsers(1);'),
                       SOURCE + b'\0', 'text'):
            with self.subTest(source=source), self.assertRaises(ValueError):
                isolate_gatekeeper_users(source, 'a')
        for slot in ('', '_b', None, 'c'):
            with self.subTest(slot=slot), self.assertRaises(ValueError):
                isolate_gatekeeper_users(SOURCE, slot)


class ShippedGatekeeperPolicyTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        root = Path(__file__).resolve().parents[2]
        cls.evidence = root / 'local-fixtures/gatekeeper'
        if not (cls.evidence / 'gatekeeperd-a').exists():
            raise unittest.SkipTest('exact admitted proprietary artifacts are local-only')

    def test_exact_shipped_artifacts_change_only_admitted_instructions(self):
        for slot, filename in [('a', 'gatekeeperd-a'), ('b', 'gatekeeperd')]:
            original = (self.evidence / filename).read_bytes()
            patched = patch_shipped_gatekeeper(original, slot)
            expected = bytearray(original)
            # Unconditional branch to bookkeeping after successful coldboot marker creation.
            expected[0x8acc:0x8ad0] = bytes.fromhex('f1ffff17')
            if slot == 'b':
                # Fixed local GSI-compatible namespace; no global GSI property changes.
                expected[0x8848:0x884c] = bytes.fromhex('29008052')
            self.assertEqual(patched, bytes(expected))
            self.assertEqual(len(patched), len(original))

    def test_unknown_wrong_slot_and_repatch_are_rejected(self):
        original = (self.evidence / 'gatekeeperd').read_bytes()
        bad = bytearray(original)
        bad[-1] ^= 1
        for data, slot in [(bytes(bad), 'b'), (original, 'a'),
                           (original, 'c'), (b'', 'b'), ('text', 'b'),
                           (patch_shipped_gatekeeper(original, 'b'), 'b')]:
            with self.subTest(slot=slot, size=len(data)), self.assertRaises(ValueError):
                patch_shipped_gatekeeper(data, slot)


if __name__ == '__main__':
    unittest.main()
