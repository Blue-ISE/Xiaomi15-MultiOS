# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Disable Xiaomi's stock inactive-slot reuse at its existing init entry."""
import re


def disable_stock_ab_reuse(source: bytes) -> bytes:
    if not isinstance(source, bytes) or b'\x00' in source:
        raise ValueError('ordinary init rc bytes required')
    call = re.compile(rb'(?m)^([ \t]+)exec - root -- /system/bin/vdc AB reuse[ \t]*(\r?\n|$)')
    active = [line for line in source.splitlines() if not line.lstrip().startswith(b'#')]
    if len(call.findall(source)) != 4 or sum(b'/system/bin/vdc AB reuse' in line for line in active) != 4:
        raise ValueError('expected four stock AB reuse commands; source drift requires review')
    result = call.sub(rb'\1# MultiOS: the inactive slot belongs to the peer Android system.\2', source)
    if any(b'/system/bin/vdc AB reuse' in line for line in result.splitlines()
           if not line.lstrip().startswith(b'#')):
        raise ValueError('unsupported stock AB reuse command')
    return result
