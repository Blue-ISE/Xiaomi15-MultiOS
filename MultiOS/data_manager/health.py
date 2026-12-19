# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""离线共享池健康判定；不执行设备操作或实际写入限流。"""
import hashlib
import json
import re

STATES = {"Unknown", "Healthy", "LowWater", "Quiescing", "RecoveryRequired"}
POLICY_FIELDS = {"data_block_bytes", "metadata_block_bytes",
                 "min_data_free_blocks", "min_metadata_free_blocks"}


def _policy_digest(policy):
    if (not isinstance(policy, dict) or set(policy) != POLICY_FIELDS or
            any(type(v) is not int or v <= 0 for v in policy.values())):
        raise ValueError("policy requires explicit positive integer blocks and block sizes")
    return hashlib.sha256(json.dumps(policy, sort_keys=True).encode()).hexdigest()


def initial_state(pool_id, policy):
    if not isinstance(pool_id, str) or not pool_id.strip():
        raise ValueError("pool identity required")
    return dict(schema=1, state="Unknown", pool_id=pool_id, sequence=-1,
                policy_digest=_policy_digest(policy), reasons=["no_observation"])


def transition(previous, observation, policy):
    """返回新状态；异常采样锁存故障，损坏的前态或policy抛ValueError。"""
    policy_digest = _policy_digest(policy)
    if (not isinstance(previous, dict) or set(previous) !=
            {"schema", "state", "pool_id", "sequence", "policy_digest", "reasons"} or
            type(previous["schema"]) is not int or previous["schema"] != 1 or
            not isinstance(previous["state"], str) or previous["state"] not in STATES or
            not isinstance(previous["pool_id"], str) or not previous["pool_id"].strip() or
            type(previous["sequence"]) is not int or previous["sequence"] < -1 or
            not isinstance(previous["policy_digest"], str) or
            not re.fullmatch(r"[0-9a-f]{64}", previous["policy_digest"]) or
            not isinstance(previous["reasons"], list) or
            any(not isinstance(x, str) for x in previous["reasons"])):
        raise ValueError("invalid persisted health state")
    result = dict(previous, reasons=[])
    if previous["state"] == "RecoveryRequired":
        result["reasons"].append("latched_incident")
    if previous["policy_digest"] != policy_digest:
        result["reasons"].append("policy_changed")
    required = {"sequence", "pool_id", "pool_mode", "data_used_blocks", "data_total_blocks",
                "metadata_used_blocks", "metadata_total_blocks", "checkpoint_flags",
                "io_error", "writes_quiesced"}
    try:
        if not isinstance(observation, dict) or set(observation) != required:
            raise ValueError()
        if type(observation["sequence"]) is not int or observation["sequence"] < 0:
            raise ValueError()
        if not isinstance(observation["pool_id"], str):
            raise ValueError()
        if observation["pool_mode"] not in {"rw", "ro", "fail", "out_of_data_space"}:
            raise ValueError()
        if any(type(observation[k]) is not bool for k in ("io_error", "writes_quiesced")):
            raise ValueError()
        for kind in ("data", "metadata"):
            used, total = (observation[kind + suffix] for suffix in ("_used_blocks", "_total_blocks"))
            if (type(used) is not int or type(total) is not int or
                    not 0 <= used <= total or total <= 0 or
                    policy["min_" + kind + "_free_blocks"] > total):
                raise ValueError()
        flags = observation["checkpoint_flags"]
        if (not isinstance(flags, dict) or set(flags) != {"a", "b"} or
                any(type(v) is not int or not 0 <= v <= 0xffffffff for v in flags.values())):
            raise ValueError()
    except (ValueError, TypeError):
        result.update(state="RecoveryRequired")
        result["reasons"].append("invalid_or_incomplete_observation")
        return result
    if observation["sequence"] <= previous["sequence"]:
        result["reasons"].append("stale_observation")
    else:
        result["sequence"] = observation["sequence"]
    if observation["pool_id"] != previous["pool_id"]:
        result["reasons"].append("pool_changed")
    if observation["pool_mode"] != "rw":
        result["reasons"].append("pool_not_writable")
    if observation["io_error"]:
        result["reasons"].append("io_error")
    if any(v & 8 for v in flags.values()):
        result["reasons"].append("checkpoint_error")
    free = {kind: observation[kind + "_total_blocks"] - observation[kind + "_used_blocks"]
            for kind in ("data", "metadata")}
    if any(v == 0 for v in free.values()):
        result["reasons"].append("physical_capacity_exhausted")
    if result["reasons"]:
        result["state"] = "RecoveryRequired"
    elif observation["writes_quiesced"]:
        result.update(state="Quiescing", reasons=["writes_already_quiesced"])
    elif any(free[k] < policy["min_" + k + "_free_blocks"] for k in free):
        result.update(state="LowWater", reasons=["physical_reserve_low"])
    else:
        result.update(state="Healthy", reasons=["complete_healthy_observation"])
    return result
