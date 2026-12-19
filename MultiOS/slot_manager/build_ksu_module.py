# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Package the small, self-contained KernelSU switch module, without a toolchain."""
import hashlib
import json
from pathlib import Path
import stat
import zipfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = Path(__file__).with_name("ksu")
OUT = ROOT / "out/ksu"


def build():
    OUT.mkdir(parents=True, exist_ok=True)
    pins = json.loads((SOURCE / "third_party/sources.json").read_text(encoding="utf-8"))
    for relative, entry in pins["files"].items():
        assert hashlib.sha256((SOURCE / relative).read_bytes()).hexdigest() == entry["sha256"], relative
    properties = dict(line.split("=", 1) for line in (SOURCE / "module.prop").read_text(encoding="utf-8").splitlines() if "=" in line)
    target = OUT / f"MultiOS-System-Switch-v{properties['version']}.zip"
    entries = {}
    with zipfile.ZipFile(target, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(SOURCE.rglob("*")):
            if not path.is_file():
                continue
            data = path.read_bytes()
            assert b"\r\n" not in data, path
            name = path.relative_to(SOURCE).as_posix()
            info = zipfile.ZipInfo(name, date_time=(2026, 11, 9, 0, 0, 0))
            info.create_system = 3
            mode = 0o755 if path.suffix == ".sh" else 0o644
            info.external_attr = (stat.S_IFREG | mode) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, data)
            entries[name] = dict(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
    manifest = dict(zip=target.name, bytes=target.stat().st_size,
                    sha256=hashlib.sha256(target.read_bytes()).hexdigest(), files=entries)
    (OUT / "package.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({k: v for k, v in manifest.items() if k != "files"}, indent=2))


if __name__ == "__main__":
    build()
