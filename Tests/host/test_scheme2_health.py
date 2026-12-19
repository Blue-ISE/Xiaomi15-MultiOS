# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""共享池门禁必须拒绝缺失、过期和伪恢复采样。"""
import copy
import json
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
try:
    from MultiOS.data_manager import health
except ImportError:
    health = None

POLICY = dict(data_block_bytes=65536, metadata_block_bytes=4096,
              min_data_free_blocks=128, min_metadata_free_blocks=32)


def sample(**changes):
    result = dict(sequence=0, pool_id="lab-a", pool_mode="rw",
                  data_used_blocks=100, data_total_blocks=4096,
                  metadata_used_blocks=100, metadata_total_blocks=4096,
                  checkpoint_flags={"a": 0xc5, "b": 0xc5},
                  io_error=False, writes_quiesced=False)
    result.update(changes)
    return result


class HealthGateTests(unittest.TestCase):
    def setUp(self):
        self.assertIsNotNone(health, "scheme2 health gate is missing")
        self.initial = health.initial_state("lab-a", POLICY)

    def step(self, observation, previous=None, policy=None):
        return health.transition(previous or self.initial, observation, policy or POLICY)

    def test_normal_and_independent_physical_low_water(self):
        self.assertEqual(self.step(sample())["state"], "Healthy")
        self.assertEqual(self.step(sample(data_used_blocks=4000))["state"], "LowWater")
        self.assertEqual(self.step(sample(metadata_used_blocks=4070))["state"], "LowWater")
        self.assertEqual(self.step(sample(data_used_blocks=3968))["state"], "Healthy")
        self.assertEqual(self.step(sample(writes_quiesced=True))["state"], "Quiescing")
        self.assertEqual(self.step(sample(data_used_blocks=4000, writes_quiesced=True))["state"], "Quiescing")

    def test_cp_error_latches_after_space_released_and_json_reload(self):
        fault = self.step(sample(data_used_blocks=4096, checkpoint_flags={"a": 0xcc, "b": 0xc5}))
        self.assertEqual(fault["state"], "RecoveryRequired")
        restored = json.loads(json.dumps(fault))
        after = self.step(sample(sequence=1, data_used_blocks=3584), restored)
        self.assertEqual(after["state"], "RecoveryRequired")
        self.assertIn("latched_incident", after["reasons"])

    def test_either_filesystem_or_pool_error_requires_recovery(self):
        for change in [dict(checkpoint_flags={"a": 0xc5, "b": 0xcc}),
                       dict(pool_mode="ro"), dict(pool_mode="fail"), dict(io_error=True),
                       dict(data_used_blocks=4096), dict(metadata_used_blocks=4096)]:
            with self.subTest(change=change):
                self.assertEqual(self.step(sample(**change))["state"], "RecoveryRequired")

    def test_missing_unknown_or_ill_typed_observations_fail_closed(self):
        for field in sample():
            observation = sample()
            del observation[field]
            with self.subTest(missing=field):
                self.assertEqual(self.step(observation)["state"], "RecoveryRequired")
        for observation in [None, [], sample(sequence=True), sample(io_error=0),
                            sample(pool_mode="unknown"), sample(data_used_blocks=-1),
                            sample(metadata_total_blocks=0), sample(data_used_blocks=4097),
                            sample(checkpoint_flags={"a": True, "b": 0xc5}),
                            sample(checkpoint_flags={"a": 0xc5}),
                            sample(metadata_used_blocks="100")]:
            with self.subTest(observation=observation):
                self.assertEqual(self.step(observation)["state"], "RecoveryRequired")

    def test_sequence_pool_and_policy_cannot_be_swapped(self):
        previous = self.step(sample())
        for observation in [sample(), sample(sequence=-1), sample(sequence=1, pool_id="lab-b")]:
            self.assertEqual(self.step(observation, previous)["state"], "RecoveryRequired")
        changed = dict(POLICY, min_data_free_blocks=1)
        self.assertEqual(self.step(sample(sequence=1), previous, changed)["state"], "RecoveryRequired")

    def test_invalid_policy_and_state_are_rejected(self):
        for change in [dict(min_data_free_blocks=True), dict(metadata_block_bytes=0),
                       dict(min_metadata_free_blocks=-1)]:
            with self.assertRaises(ValueError):
                health.initial_state("lab-a", dict(POLICY, **change))
        with self.assertRaises(ValueError):
            self.step(sample(), {"state": "Healthy"})

    def test_input_objects_are_not_mutated(self):
        observation = sample()
        before = copy.deepcopy((self.initial, observation, POLICY))
        self.step(observation)
        self.assertEqual((self.initial, observation, POLICY), before)

    def test_corrupt_state_type_is_reported_as_invalid_state(self):
        for value in ([], {}, True, 1):
            bad = dict(self.initial, state=value)
            try:
                self.step(sample(), bad)
            except ValueError:
                continue
            except Exception as error:
                self.fail("corrupt state must report ValueError, got " + type(error).__name__)
            self.fail("corrupt state was accepted")


if __name__ == "__main__":
    unittest.main()
