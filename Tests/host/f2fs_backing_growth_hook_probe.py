# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Compile host probes for the generated hooks using a supplied ordinary v5 overlay."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess

HERE = Path(__file__).resolve().parent


def function(source, signature):
    start = source.index(signature)
    end = source.index("\n}", start) + 2
    return source[start:end] + "\n"


def probe(source, output, gcc):
    def read(name):
        return (source / name).read_text(encoding="utf-8")
    output.mkdir()
    envelope, segment, header, f, data = (read(n) for n in
                       ("backing-envelope.c", "segment.c", "segment.h", "file.c", "data.c"))
    body = function(segment, "static int get_new_segment(")
    a = body.index("\n\t}", body.index("/* no free section in conventional zone */")) + 3
    b = body.index("\n\t*newseg = segno;", a)
    selected = body[a:b]
    under_test = function(envelope, "void f2fs_backing_map_changed(")
    if "void f2fs_backing_section_taken_locked(" in envelope:
        under_test += function(envelope, "void f2fs_backing_section_taken_locked(")
    under_test += function(header, "static inline void __set_inuse(")
    under_test += """static void probe_select(struct f2fs_sb_info *sbi, unsigned int segno)
{
	__attribute__((unused)) struct free_segmap_info *free_i = FREE_I(sbi);
	__attribute__((unused)) bool took_section;
""" + selected + "\n}\n"
    under_test += function(f, "int f2fs_do_shutdown(")
    if "bool f2fs_backing_write_extent(" in envelope:
        under_test += function(envelope, "bool f2fs_backing_write_extent(")
    iomap = function(data, "static int f2fs_iomap_begin(")
    a = iomap.index("return -EINVAL;", iomap.index("if (WARN_ON_ONCE(map.m_pblk == NEW_ADDR))")) + len("return -EINVAL;")
    b = iomap.index("iomap->length =", a)
    under_test += """static int probe_dio(struct f2fs_sb_info *inode,
		unsigned int flags, unsigned int block, unsigned int length)
{
	struct { unsigned int m_pblk, m_len; } map = { block, length };
	(void)inode; (void)flags; (void)map;
""" + iomap[a:b] + "return 0;\n}\n"
    (output / "growth-hooks-under-test.h").write_bytes(under_test.encode())
    shutil.copyfile(HERE / "f2fs_backing_growth_hook_test.c", output / "test.c")
    shutil.copyfile(source / "f2fs_backing_growth_core.h", output / "f2fs_backing_growth_core.h")
    records = []
    for args in ([str(gcc), "-std=c11", "-Wall", "-Wextra", "-Werror",
                  "-Wno-unused-function", "-O2", "test.c", "-o", "test.exe"],
                 [str(output.resolve() / "test.exe")]):
        flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
        p = subprocess.run(args, cwd=output, creationflags=flags, stdin=subprocess.DEVNULL,
                           capture_output=True, shell=False, timeout=40)
        records.append(dict(argv=args, creationflags=flags, stdin="DEVNULL", rc=p.returncode,
                            stdout=p.stdout.decode(errors="replace"), stderr=p.stderr.decode(errors="replace")))
        if p.returncode:
            break
    result = dict(source=str(source), extracted_sha256=hashlib.sha256(under_test.encode()).hexdigest(),
                  commands=records)
    (output / "receipt.json").write_bytes((json.dumps(result, indent=2) + "\n").encode())
    print(records[-1]["stdout"], records[-1]["stderr"])
    return records[-1]["rc"]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("source", "output", "gcc"):
        parser.add_argument("--" + arg, required=True, type=Path)
    args = parser.parse_args()
    raise SystemExit(probe(args.source, args.output, args.gcc))
