# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""只读校验输入并列出安装阶段；绝不生成或执行刷写命令。"""
import hashlib
from contextlib import contextmanager
import os
from pathlib import Path, PurePosixPath, PureWindowsPath
import re
import stat

SLOT_ROLES = {"boot", "init_boot", "vendor_boot", "dtbo", "vbmeta", "vbmeta_system",
              "recovery", "logical_images"}
IMPLEMENTATION_BLOCKERS = [
    "device_executor_not_implemented",
    "device_layout_and_rollback_not_validated",
    "android_wrapped_keys_and_two_boots_not_validated",
    "all_writer_capacity_enforcement_not_implemented",
]


def safe_path(root, relative):
    """限定普通目录树内的文件；不跟随链接或Windows reparse对象。"""
    if not isinstance(relative, str) or not relative or "\\" in relative or ":" in relative:
        raise ValueError("a canonical relative POSIX path is required")
    path = PurePosixPath(relative)
    if (path.is_absolute() or PureWindowsPath(relative).drive or
            any(p in {".", "..", ""} for p in relative.split("/"))):
        raise ValueError("path must remain inside the input root")
    root = Path(root)
    # Also reject links in the supplied root's ancestor chain.
    current = Path(root.absolute().anchor)
    for part in root.absolute().parts[1:] + path.parts:
        current = current / part
        try:
            info = current.lstat()
        except FileNotFoundError:
            continue
        if stat.S_ISLNK(info.st_mode) or getattr(info, "st_file_attributes", 0) & 0x400:
            raise ValueError("symlink or reparse input is forbidden")
    target = root.absolute().joinpath(*path.parts)
    if target.exists() and not target.is_file():
        raise ValueError("input must be a regular file")
    return target


def _opened_path(descriptor):
    """从实际打开的内核文件对象取得路径，不重新解析输入路径。"""
    if os.name == "nt":
        import ctypes
        import msvcrt
        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        query = kernel.GetFinalPathNameByHandleW
        query.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32]
        query.restype = ctypes.c_uint32
        buffer = ctypes.create_unicode_buffer(32768)
        count = query(msvcrt.get_osfhandle(descriptor), buffer, len(buffer), 0)
        if not 0 < count < len(buffer):
            raise ValueError("cannot resolve opened file handle")
        name = buffer.value
        if name.startswith("\\\\?\\UNC\\"):
            name = "\\\\" + name[8:]
        elif name.startswith("\\\\?\\"):
            name = name[4:]
    else:
        name = os.readlink("/proc/self/fd/" + str(descriptor))
        if name.endswith(" (deleted)"):
            raise ValueError("input was unlinked while open")
    return Path(name)


@contextmanager
def _regular_stream(path, root):
    descriptor = os.open(path, os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0) |
                         getattr(os, "O_NONBLOCK", 0) | getattr(os, "O_BINARY", 0))
    with os.fdopen(descriptor, "rb") as stream:
        before = os.fstat(stream.fileno())
        if not stat.S_ISREG(before.st_mode):
            raise ValueError("input must be a regular file")
        # Keep the nominal boundary lexical: resolving a newly swapped root could widen it.
        expected = Path(os.path.abspath(path))
        boundary = Path(os.path.abspath(root))
        actual = _opened_path(stream.fileno())
        if actual != expected or not actual.is_relative_to(boundary):
            raise ValueError("opened file differs from the validated path or root")
        yield stream, before
        after = os.fstat(stream.fileno())
        stamp = lambda s: (s.st_dev, s.st_ino, s.st_size, s.st_mtime_ns)
        if stamp(before) != stamp(after) or _opened_path(stream.fileno()) != actual:
            raise ValueError("input changed while reading")


def file_digest(path, *, root=None):
    with _regular_stream(path, root if root is not None else Path(path).parent) as (stream, info):
        sha = hashlib.file_digest(stream, "sha256").hexdigest()
        return info.st_size, sha


def read_verified_bytes(path, root, expected_sha256, expected_bytes=None):
    """返回实际通过摘要校验的同一份有界字节，供解析使用。"""
    limit = expected_bytes if expected_bytes is not None else 1024 * 1024
    with _regular_stream(path, root) as (stream, info):
        data = stream.read(limit + 1)
        if (len(data) > limit or (expected_bytes is not None and len(data) != expected_bytes) or
                hashlib.sha256(data).hexdigest() != expected_sha256):
            raise ValueError("parsed bytes do not match pinned evidence")
        return data


def build_plan(manifest, root, mode="install", slot=None):
    if mode not in {"install", "update"} or (mode == "update" and slot not in {"a", "b"}):
        raise ValueError("update requires an explicit a/b target slot")
    if mode == "install" and slot is not None:
        raise ValueError("initial install always covers both slots")
    if (not isinstance(manifest, dict) or set(manifest) != {"schema", "device", "artifacts"} or
            type(manifest["schema"]) is not int or manifest["schema"] != 1 or
            manifest["device"] != "dada" or not isinstance(manifest["artifacts"], list)):
        raise ValueError("unsupported deployment manifest")
    if not Path(root).is_dir():
        raise ValueError("input root must be a directory")
    found = set()
    files = []
    for item in manifest["artifacts"]:
        if not isinstance(item, dict) or set(item) != {"slot", "role", "path", "bytes", "sha256"}:
            raise ValueError("invalid artifact record")
        s, role = item["slot"], item["role"]
        if not isinstance(s, str) or not isinstance(role, str):
            raise ValueError("slot and role must be strings")
        if not ((s in {"a", "b"} and role in SLOT_ROLES) or (s == "shared" and role == "maintenance")):
            raise ValueError("unsupported or unsafe artifact role")
        key = s + ":" + role
        if key in found:
            raise ValueError("duplicate slot/role")
        found.add(key)
        if (type(item["bytes"]) is not int or not 0 < item["bytes"] <= 16 * 1024**3 or
                not isinstance(item["sha256"], str) or not re.fullmatch("[0-9a-f]{64}", item["sha256"])):
            raise ValueError("invalid artifact size or SHA256")
        path = safe_path(root, item["path"])
        # An update may consume a full catalog but only checks the selected slot and maintenance.
        if mode == "update" and s not in {slot, "shared"}:
            continue
        record = dict(item, verified=False)
        try:
            size, sha = file_digest(path, root=root)
            record.update(actual_bytes=size, actual_sha256=sha,
                          verified=size == item["bytes"] and sha == item["sha256"])
            if not record["verified"]:
                record["error"] = "content_mismatch"
        except FileNotFoundError:
            record["error"] = "file_missing"
        except OSError:
            record["error"] = "file_unreadable"
        files.append(record)
    slots = ("a", "b") if mode == "install" else (slot,)
    required = {s + ":" + role for s in slots for role in SLOT_ROLES} | {"shared:maintenance"}
    missing = sorted(required - found)
    blockers = ["missing_input:" + key for key in missing]
    blockers += ["invalid_input:" + x["slot"] + ":" + x["role"] for x in files if not x["verified"]]
    inputs_complete = not blockers
    blockers += IMPLEMENTATION_BLOCKERS
    stages = [dict(id="validate_inputs", scope="read_only"),
              dict(id="capture_current_snapshot", scope="read_only")]
    if mode == "install":
        stages += [dict(id="prepare_layout", scope="both"),
                   dict(id="install_slot_a", scope="a"), dict(id="install_slot_b", scope="b"),
                   dict(id="initialize_shared_pool", scope="both"),
                   dict(id="initialize_encryption_a", scope="a"),
                   dict(id="initialize_encryption_b", scope="b"),
                   dict(id="verify_two_boots_and_rescue", scope="both")]
    else:
        stages += [dict(id="update_logical_images", scope=slot),
                   dict(id="update_boot_chain", scope=slot), dict(id="verify_target_boot", scope=slot)]
    return dict(schema=1, device="dada", status="BLOCKED", mode=mode, slot=slot,
                data_action="recreate_both" if mode == "install" else "preserve_both",
                inputs_complete=inputs_complete, execution_supported=False, deployable=False,
                missing_inputs=missing, blockers=blockers, checked_files=files, stages=stages)
