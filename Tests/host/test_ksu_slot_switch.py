# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Run the real POSIX shell controller with a fake BootControl boundary."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
LIB = ROOT / "MultiOS/slot_manager/ksu/lib/bootcontrol.sh"
BASH = Path(r"C:\Program Files\Git\bin\bash.exe") if os.name == "nt" else Path("/bin/bash")

FAKE = r'''
BC_STATE="$TEST_DIR/state"
BC_LOCK="$TEST_DIR/lock"
BC_BLOCKED_DIR="$TEST_DIR/blocked-targets"
mkdir -p "$BC_STATE"
bc_boot_id() { printf '%s\n' '11111111-1111-1111-1111-111111111111'; }
id() { echo "${TEST_UID:-0}"; }
getprop() {
 case "$1" in
 ro.product.device) echo "${TEST_DEVICE:-dada}";;
 ro.boot.slot_suffix) echo "_${TEST_CURRENT:-b}";;
 sys.boot_completed|vendor.multios.a.ready|vendor.multios.b.ready) echo "${TEST_READY:-1}";;
 ro.crypto.state) echo encrypted;;
 ro.crypto.type) echo file;;
 esac
}
bc_sync() { echo sync >> "$TEST_DIR/events"; }
bc_reboot() { echo reboot >> "$TEST_DIR/events"; }
bc_service() {
 case "$1" in
 16777215) value=${TEST_VERSION:-1};;
 1) if [ -f "$TEST_DIR/active" ]; then value=$(cat "$TEST_DIR/active"); else value=${TEST_ACTIVE:-${TEST_CURRENT_INDEX:-1}}; fi;;
 2) value=${TEST_CURRENT_INDEX:-1};;
 3) value=${TEST_SLOTS:-2};;
 4) value=${TEST_MERGE:-0};;
 6) value=${TEST_BOOTABLE:-1};;
 7) value=1;;
 9)
   echo "set:$2" >> "$TEST_DIR/events"
   if [ "${TEST_SET_FAIL:-0}" = 1 ]; then echo "Result: Parcel( ffffffff 00000000 '........')"; return 0; fi
   if [ "${TEST_READBACK_FAIL:-0}" != 1 ]; then echo "$2" > "$TEST_DIR/active"; fi
   echo "Result: Parcel( 00000000 '....')"; return 0;;
 *) return 9;;
 esac
 if [ "${TEST_BAD_PARCEL:-0}" = 1 ]; then echo 'Result: Parcel(bad)'; return 0; fi
 printf "Result: Parcel(\t00000000 %08x   '........')\n" "$value"
}
'''


class SlotSwitchTest(unittest.TestCase):
    def run_shell(self, command, **env):
        with tempfile.TemporaryDirectory() as d:
            # Bash on Git for Windows accepts forward slashes with a drive prefix.
            path = lambda p: str(p).replace("\\", "/")
            script = f'. "{path(LIB)}"\n' + FAKE + "\n" + command
            result = subprocess.run([str(BASH), "-c", script], text=True, capture_output=True,
                                    env={**os.environ, "TEST_DIR": path(d), **env})
            events = Path(d, "events")
            return result, events.read_text() if events.exists() else ""

    def test_status_does_not_write(self):
        r, events = self.run_shell("bc_status")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("current=b", r.stdout)
        self.assertIn("target=a", r.stdout)
        self.assertEqual(events, "")

    def test_b_to_a(self):
        r, events = self.run_shell("bc_switch a 11111111-1111-1111-1111-111111111111")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(events.splitlines(), ["set:0", "sync", "reboot"])

    def test_a_to_b(self):
        r, events = self.run_shell("bc_switch b 11111111-1111-1111-1111-111111111111",
                                   TEST_CURRENT="a", TEST_CURRENT_INDEX="0")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(events.splitlines(), ["set:1", "sync", "reboot"])

    def test_rejects_before_write(self):
        for env in ({"TEST_MERGE": "1"}, {"TEST_BOOTABLE": "0"}, {"TEST_READY": "0"},
                    {"TEST_BAD_PARCEL": "1"}, {"TEST_CURRENT_INDEX": "0"},
                    {"TEST_UID": "2000"}, {"TEST_DEVICE": "other"}, {"TEST_VERSION": "2"},
                    {"TEST_SLOTS": "3"}, {"TEST_ACTIVE": "0"}):
            with self.subTest(env=env):
                r, events = self.run_shell("bc_switch a 11111111-1111-1111-1111-111111111111", **env)
                self.assertNotEqual(r.returncode, 0)
                self.assertEqual(events, "")

    def test_stale_page_cannot_switch(self):
        r, events = self.run_shell("bc_switch a 22222222-2222-2222-2222-222222222222")
        self.assertNotEqual(r.returncode, 0)
        self.assertEqual(events, "")

    def test_current_slot_is_not_target(self):
        r, events = self.run_shell("bc_switch b 11111111-1111-1111-1111-111111111111")
        self.assertNotEqual(r.returncode, 0)
        self.assertEqual(events, "")

    def test_failed_set_or_readback_never_reboots(self):
        for env in ({"TEST_SET_FAIL": "1"}, {"TEST_READBACK_FAIL": "1"}):
            with self.subTest(env=env):
                r, events = self.run_shell("bc_switch a 11111111-1111-1111-1111-111111111111", **env)
                self.assertNotEqual(r.returncode, 0)
                self.assertEqual(events.splitlines(), ["set:0"])

    def test_concurrent_request_is_rejected(self):
        r, events = self.run_shell("mkdir \"$BC_LOCK\"; bc_switch a 11111111-1111-1111-1111-111111111111")
        self.assertNotEqual(r.returncode, 0)
        self.assertEqual(events, "")

    def test_invalid_target_is_rejected(self):
        r, events = self.run_shell("bc_switch recovery 11111111-1111-1111-1111-111111111111")
        self.assertNotEqual(r.returncode, 0)
        self.assertEqual(events, "")

    def test_known_failed_target_cannot_select_or_reboot(self):
        setup = 'mkdir "$BC_BLOCKED_DIR"; echo "OS4 data key rejected" > "$BC_BLOCKED_DIR/a"; '
        r, events = self.run_shell(setup + "bc_status")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("current=b", r.stdout)
        self.assertIn("switchable=0", r.stdout)
        self.assertIn("blocked_reason=OS4 data key rejected", r.stdout)
        self.assertEqual(events, "")
        r, events = self.run_shell(setup + "bc_switch a 11111111-1111-1111-1111-111111111111")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("OS4 data key rejected", r.stderr)
        self.assertEqual(events, "")


if __name__ == "__main__":
    unittest.main()
