# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""带写前日志与中断对账的实验执行器；没有手机/分区部署入口。"""
from contextlib import contextmanager
import hashlib
import json
import os
import uuid
from pathlib import Path

from .maintenance import (BLOCK, BLOCKS, SIZE, TARGETS, exclusive_lock, open_regular_rw, read_small,
                          validate_identity, write_all, write_new)
from .planner import _opened_path, safe_path


class RecoveryRequired(RuntimeError):
    pass


def canonical(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":")).encode()


def sha(data):
    return hashlib.sha256(data).hexdigest()


@contextmanager
def locked_journal(root):
    safe_path(root, "session.lock")
    root.mkdir(mode=0o700, exist_ok=True)
    with exclusive_lock(root, "session.lock"):
        yield


class Journal:
    def __init__(self, root):
        self.path = root / "journal.jsonl"
        self.tail = root / "tail.json"
        self.fd = open_regular_rw(self.path, root, os.O_CREAT | os.O_APPEND)
        self.records = []
        try:
            if os.fstat(self.fd).st_size > 1024 * 1024:
                raise RecoveryRequired("journal exceeds experiment bound")
            os.lseek(self.fd, 0, os.SEEK_SET)
            data = os.read(self.fd, 1024 * 1024 + 1)
            if data and not data.endswith(b"\n"):
                raise RecoveryRequired("torn journal: preserve original")
            for line in data.splitlines():
                value = json.loads(line)
                if (not isinstance(value, dict) or set(value) != {"index", "previous", "event", "data", "digest"} or
                        type(value["index"]) is not int or value["index"] != len(self.records) or
                        value["previous"] != (self.records[-1]["digest"] if self.records else "0" * 64)):
                    raise RecoveryRequired("invalid journal sequence")
                payload = {k: v for k, v in value.items() if k != "digest"}
                if sha(canonical(payload)) != value["digest"]:
                    raise RecoveryRequired("journal checksum mismatch")
                self.records.append(value)
            if self.records:
                tail = json.loads(read_small(self.tail, root, 4096))
                expected = dict(records=len(self.records), digest=self.records[-1]["digest"], bytes=len(data))
                if tail != expected:
                    raise RecoveryRequired("journal differs from independently committed tail")
            elif self.tail.exists():
                raise RecoveryRequired("committed journal was truncated to empty")
        except BaseException:
            os.close(self.fd)
            raise

    def append(self, event, data):
        if _opened_path(self.fd) != self.path:
            raise RecoveryRequired("journal path changed")
        value = dict(index=len(self.records), previous=self.records[-1]["digest"] if self.records else "0" * 64,
                     event=event, data=data)
        value["digest"] = sha(canonical(value))
        write_all(self.fd, canonical(value) + b"\n")
        os.fsync(self.fd)
        self.records.append(value)
        # A separate atomic tail commitment detects deletion of otherwise valid complete suffix lines.
        temporary = self.path.parent / ("tail-" + uuid.uuid4().hex + ".next")
        tail = dict(records=len(self.records), digest=value["digest"], bytes=os.fstat(self.fd).st_size)
        write_new(temporary, self.path.parent, canonical(tail))
        os.replace(temporary, self.tail)

    def close(self):
        os.close(self.fd)


def execute_lab(images, transport, journal_dir, after_write=None):
    if (not isinstance(images, dict) or set(images) != set(TARGETS) or
            any(type(data) is not bytes or len(data) != SIZE for data in images.values())):
        raise ValueError("two fixed 8192-byte lab images required")
    images = dict(images)
    endpoint = validate_identity(transport.identity())
    binding = dict(scope="maintenance-lab", endpoint=endpoint,
                   images={t: dict(bytes=SIZE, sha256=sha(images[t])) for t in TARGETS})
    root = Path(journal_dir).absolute()
    try:
        with transport.session(), locked_journal(root):
            journal = Journal(root)
            try:
                return _execute(images, transport, root, binding, journal, after_write)
            finally:
                journal.close()
    except (ValueError, OSError) as error:
        raise RecoveryRequired(str(error)) from error


def _execute(images, transport, root, binding, journal, after_write):
    if not journal.records:
        journal.append("begin", binding)
    if journal.records[0]["event"] != "begin" or journal.records[0]["data"] != binding:
        raise RecoveryRequired("source or backend identity differs from original transaction")
    snapshots = {}
    confirmed = 0
    pending = None
    done = False
    operations = [(t, i) for t in TARGETS for i in range(BLOCKS)]
    for record in journal.records[1:]:
        event, data = record["event"], record["data"]
        if done or not isinstance(data, dict):
            raise RecoveryRequired("invalid journal transition")
        if event == "snapshot":
            target = data.get("target")
            if (confirmed or pending is not None or target not in TARGETS or target in snapshots or
                    set(data) != {"target", "sha256"}):
                raise RecoveryRequired("invalid snapshot transition")
            original = read_small(root / (target + ".snapshot"), root, SIZE)
            if len(original) != SIZE or sha(original) != data["sha256"]:
                raise RecoveryRequired("original snapshot changed")
            snapshots[target] = original
        elif event == "intent":
            if set(snapshots) != set(TARGETS) or pending is not None or confirmed >= len(operations):
                raise RecoveryRequired("write before both snapshots or duplicate intent")
            target, block = operations[confirmed]
            expected = dict(operation=confirmed, before_sha256=sha(snapshots[target][block*BLOCK:(block+1)*BLOCK]),
                            after_sha256=sha(images[target][block*BLOCK:(block+1)*BLOCK]))
            if data != expected:
                raise RecoveryRequired("intent differs from bound operation")
            pending = confirmed
        elif event == "verified":
            if pending != confirmed or data != {"operation": confirmed}:
                raise RecoveryRequired("verification without corresponding intent")
            confirmed += 1
            pending = None
        elif event == "done":
            if confirmed != len(operations) or pending is not None or data != binding["images"]:
                raise RecoveryRequired("premature completion")
            done = True
        else:
            raise RecoveryRequired("unknown journal event")
    for target in TARGETS:
        if target not in snapshots:
            if confirmed or pending is not None:
                raise RecoveryRequired("original snapshots missing")
            original = b"".join(transport.read(target, i) for i in range(BLOCKS))
            if len(original) != SIZE:
                raise RecoveryRequired("incomplete endpoint snapshot")
            path = root / (target + ".snapshot")
            if path.exists():
                if read_small(path, root, SIZE) != original:
                    raise RecoveryRequired("orphan snapshot differs; preserve for investigation")
            else:
                write_new(path, root, original)
            journal.append("snapshot", dict(target=target, sha256=sha(original)))
            snapshots[target] = original
    for target, block in operations[:confirmed]:
        if transport.read(target, block) != images[target][block*BLOCK:(block+1)*BLOCK]:
            raise RecoveryRequired("previously verified block changed")
    writes = reconciled = 0
    for number in range(confirmed, len(operations)):
        target, block = operations[number]
        desired = images[target][block*BLOCK:(block+1)*BLOCK]
        original = snapshots[target][block*BLOCK:(block+1)*BLOCK]
        if pending is None:
            journal.append("intent", dict(operation=number, before_sha256=sha(original), after_sha256=sha(desired)))
        current = transport.read(target, block)
        if current == desired:
            reconciled += 1
        elif current == original:
            transport.write(target, block, desired)
            writes += 1
            if after_write is not None:
                after_write(target, block)
        else:
            raise RecoveryRequired("unrecognized/torn block; automatic overwrite refused")
        if transport.read(target, block) != desired:
            raise RecoveryRequired("readback differs after write")
        journal.append("verified", dict(operation=number))
        pending = None
    readback = {t: sha(b"".join(transport.read(t, i) for i in range(BLOCKS))) for t in TARGETS}
    if any(readback[t] != binding["images"][t]["sha256"] for t in TARGETS):
        raise RecoveryRequired("complete readback mismatch")
    if not done:
        journal.append("done", binding["images"])
    return dict(status="COMPLETE_LAB_TRANSACTION", scope="maintenance-lab", deployable=False,
                writes=writes, reconciled_blocks=reconciled, verified_blocks=len(operations),
                readback_sha256=readback, journal=str(journal.path), backend_id=binding["endpoint"]["backend_id"])
