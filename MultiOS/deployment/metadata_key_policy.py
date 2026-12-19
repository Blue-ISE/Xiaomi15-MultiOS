# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Prevent one independent Android installation from deleting peer hardware keys.

This changes only vold's metadata-initialization cleanup policy. It neither
generates nor upgrades keys, and preserves the normal FBE/encryption settings.
"""
import re


KEY = b'ro.crypto.metadata_init_delete_all_keys.enabled'


def disable_global_key_cleanup(source: bytes) -> bytes:
    if not isinstance(source, bytes) or b'\0' in source:
        raise ValueError('raw build.prop bytes without NUL required')
    rows = source.splitlines(keepends=True)
    found = []
    for index, line in enumerate(rows):
        content = line.rstrip(b'\r\n')
        if content.lstrip().startswith(b'#'):
            continue
        match = re.fullmatch(rb'(\s*' + re.escape(KEY) + rb'\s*=\s*)([^\r\n]*?)([ \t]*)', content)
        if not match:
            continue
        if match[2] not in (b'true', b'false'):
            raise ValueError('unexpected global metadata cleanup policy value')
        found.append(index)
        ending = line[len(content):]
        rows[index] = match[1] + b'false' + match[3] + ending
    if len(found) > 1:
        raise ValueError('duplicate global metadata cleanup policy')
    if found:
        return b''.join(rows)
    newline = b'\r\n' if b'\r\n' in source else b'\n'
    return source + (b'' if not source or source.endswith(b'\n') else newline) + KEY + b'=false' + newline
