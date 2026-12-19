# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Run device-free checks from a Git checkout or a source archive."""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

# The second value is the minimum number of existing cases, not a ceiling.
CORE = {
    "test_shared_pool_capacity": 13,
    "test_ksu_slot_switch": 10,
    "test_android_shared_capacity_patch": 6,
    "test_source_release": 3,
    "test_stock_ab_reuse_policy": 3,
    "test_metadata_key_policy": 5,
    "test_gatekeeper_isolation_policy.GatekeeperIsolationPolicyTest": 4,
    "test_init_gate_candidate": 4,
    "test_scheme2_health": 8,
    "test_thin_chunk_split": 5,
}


def check_index():
    if not (ROOT / ".git").exists():
        print("Source archive: Git index checks unavailable.", flush=True)
        return
    entries = subprocess.check_output(["git", "ls-files", "--stage", "-z"], cwd=ROOT)
    names = []
    for entry in entries.split(b"\0"):
        if not entry:
            continue
        meta, name = entry.split(b"\t", 1)
        if meta.split()[0] not in (b"100644", b"100755"):
            raise SystemExit("Review symlinks, submodules or non-file entries before merging.")
        names.append(name)
    ignored = subprocess.run(
        ["git", "check-ignore", "--no-index", "--stdin", "-z"],
        input=b"\0".join(names) + b"\0", cwd=ROOT, capture_output=True,
    )
    if ignored.returncode == 0:
        raise SystemExit("Tracked files match ignore rules. Check git ls-files -ci --exclude-standard.")
    if ignored.returncode != 1:
        raise SystemExit("Cannot verify the Git index.")


def run_python(storage):
    cases = dict(CORE)
    if storage:
        cases["test_backing_core"] = 2
    suite = unittest.TestSuite()
    loader = unittest.TestLoader()
    for name, minimum in cases.items():
        group = loader.loadTestsFromName(name)
        if group.countTestCases() < minimum:
            raise SystemExit(f"{name}: expected at least {minimum} tests.")
        suite.addTests(group)
    if loader.errors:
        raise SystemExit("\n".join(loader.errors))
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    if not result.wasSuccessful() or result.skipped or result.expectedFailures:
        raise SystemExit("Required host tests must pass without skips or expected failures.")


def run_webui():
    output = subprocess.check_output(
        ["node", "--experimental-vm-modules", "--test", "--test-reporter=tap",
         "Tests/host/test_ksu_switch_webui.cjs"], cwd=ROOT, text=True, encoding="utf-8",
    )
    print(output, end="")
    counts = dict(re.findall(r"^# (tests|pass|skipped|todo) (\d+)$", output, re.M))
    if (int(counts.get("pass", 0)) < 4 or counts.get("pass") != counts.get("tests")
            or counts.get("skipped") != "0" or counts.get("todo") != "0"):
        raise SystemExit("Expected at least four passing WebUI tests with no omissions.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--storage-protection", action="store_true",
                        help="also require both F2FS backing tests and a C compiler")
    args = parser.parse_args()
    check_index()
    run_python(args.storage_protection)
    run_webui()
