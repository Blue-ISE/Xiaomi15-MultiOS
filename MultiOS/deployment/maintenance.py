# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""受限维护实验端；只操作新建普通文件，不接受物理设备路径。"""
import json
import os
from pathlib import Path
import re
import stat
import uuid
from contextlib import contextmanager

from .planner import _opened_path, _regular_stream, safe_path

TARGETS = ("boot_a", "boot_b")
BLOCK = 512
BLOCKS = 16
SIZE = BLOCK * BLOCKS


def identity(backend_id):
    return dict(protocol=1, scope="maintenance-lab", backend_id=backend_id,
                block_bytes=BLOCK, blocks_per_target=BLOCKS, targets=list(TARGETS))


def validate_identity(value):
    if (not isinstance(value, dict) or set(value) != set(identity("")) or
            type(value["protocol"]) is not int or value["protocol"] != 1 or
            value["scope"] != "maintenance-lab" or value["targets"] != list(TARGETS) or
            type(value["block_bytes"]) is not int or value["block_bytes"] != BLOCK or
            type(value["blocks_per_target"]) is not int or value["blocks_per_target"] != BLOCKS or
            not isinstance(value["backend_id"], str) or not re.fullmatch("[0-9a-f]{32}", value["backend_id"])):
        raise ValueError("fixed maintenance-lab endpoint required")
    return value


def validate_block(target, block, data=None):
    if (not isinstance(target, str) or target not in TARGETS or
            type(block) is not int or not 0 <= block < BLOCKS or
            (data is not None and (type(data) is not bytes or len(data) != BLOCK))):
        raise ValueError("fixed lab target and 512-byte block required")


def open_regular_rw(path, root, flags=0):
    path = Path(path).absolute()
    safe_path(root, path.name)
    fd = os.open(path, os.O_RDWR | flags | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_BINARY", 0), 0o600)
    try:
        info = os.fstat(fd)
        if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1 or _opened_path(fd) != path:
            raise ValueError("regular owned path required")
        return fd
    except BaseException:
        os.close(fd)
        raise


def write_all(fd, data):
    while data:
        info = os.fstat(fd)
        if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
            raise ValueError("writable experiment files must have exactly one link")
        written = os.write(fd, data)
        if written <= 0:
            raise OSError("short maintenance write")
        data = data[written:]


def write_new(path, root, data):
    fd = open_regular_rw(path, root, os.O_CREAT | os.O_EXCL)
    try:
        write_all(fd, data)
        os.fsync(fd)
    finally:
        os.close(fd)


def read_small(path, root, maximum):
    with _regular_stream(path, root) as (stream, info):
        if info.st_size > maximum or info.st_nlink != 1:
            raise ValueError("oversized maintenance file")
        return stream.read(maximum + 1)


@contextmanager
def exclusive_lock(root, name):
    fd = open_regular_rw(Path(root) / name, root, os.O_CREAT)
    acquired = False
    try:
        if os.fstat(fd).st_size == 0:
            write_all(fd, b"0")
            os.fsync(fd)
        os.lseek(fd, 0, os.SEEK_SET)
        if os.name == "nt":
            import msvcrt
            msvcrt.locking(fd, msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        acquired = True
        yield
    finally:
        if acquired:
            os.lseek(fd, 0, os.SEEK_SET)
            if os.name == "nt":
                msvcrt.locking(fd, msvcrt.LK_UNLCK, 1)
            else:
                fcntl.flock(fd, fcntl.LOCK_UN)
        os.close(fd)


class FileLab:
    @classmethod
    def create(cls, directory):
        root = Path(directory).absolute()
        if root.exists() or root.is_symlink():
            raise FileExistsError(root)
        safe_path(root, ".multios-directory-check")
        root.mkdir(mode=0o700)  # exclusive: never reuse an existing user directory
        value = identity(uuid.uuid4().hex)
        write_new(root / "identity.json", root, json.dumps(value, sort_keys=True).encode())
        for target, byte in zip(TARGETS, (b"A", b"B")):
            write_new(root / (target + ".raw"), root, byte * SIZE)
        return cls(root)

    def __init__(self, directory):
        self.root = Path(directory).absolute()
        safe_path(self.root, "identity.json")
        self._identity = validate_identity(json.loads(read_small(self.root / "identity.json", self.root, 4096)))
        self.fds = {}
        try:
            for target in TARGETS:
                fd = open_regular_rw(self.root / (target + ".raw"), self.root)
                self.fds[target] = fd
                self._check(target)
        except BaseException:
            self.close()
            raise

    def _check(self, target):
        fd = self.fds[target]
        info = os.fstat(fd)
        if (info.st_size != SIZE or info.st_nlink != 1 or
                _opened_path(fd) != self.root / (target + ".raw")):
            raise ValueError("lab backing file changed")
        return fd

    def identity(self):
        return json.loads(json.dumps(self._identity))

    def session(self):
        return exclusive_lock(self.root, "endpoint.lock")

    def read(self, target, block):
        validate_block(target, block)
        fd = self._check(target)
        os.lseek(fd, block * BLOCK, os.SEEK_SET)
        data = os.read(fd, BLOCK)
        if len(data) != BLOCK:
            raise ValueError("short lab read")
        self._check(target)
        return data

    def write(self, target, block, data):
        validate_block(target, block, data)
        fd = self._check(target)
        os.lseek(fd, block * BLOCK, os.SEEK_SET)
        write_all(fd, data)
        os.fsync(fd)
        self._check(target)

    def close(self):
        for fd in self.fds.values():
            os.close(fd)
        self.fds.clear()
