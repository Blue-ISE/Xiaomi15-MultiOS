# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Offline transform for the two admitted Qualcomm BootControl artifacts."""
import hashlib


def patch_shipped_bootcontrol(source: bytes, slot: str) -> bytes:
    admitted = {
        'a': ('3d9ec25d7fac980dd5d629262a8a385423420c48d9ee0dc6756ad1b46dc5bf5e', 0x7703),
        'b': ('70bf92d798fd176503e61eb4dd4e301ed65745a70a1dbc0a7e878e9087d20c02', 0x575c),
    }
    if not isinstance(source, bytes) or slot not in admitted:
        raise ValueError('exact admitted BootControl artifact and installation slot required')
    expected, offset = admitted[slot]
    if hashlib.sha256(source).hexdigest() != expected:
        raise ValueError('exact admitted BootControl artifact and installation slot required')
    # Both original arrays use fixed 72-byte names. hosd_a/b do not exist on
    # this installation; the transaction code and table bounds stay intact.
    # Add the omitted countrycode pair to the existing Qualcomm GPT update.
    if source[offset:offset + 72] != b'hosd' + bytes(68):
        raise ValueError('admitted fixed-width partition-list entry changed')
    return source[:offset] + b'countrycode' + bytes(61) + source[offset + 72:]


def patch_os4_vbmeta_system(source: bytes) -> bytes:
    """Add the missing AVB child pair to the admitted countrycode-fixed A HAL."""
    expected = '6d3445d1fe084941084347189b5bfdc58104d9c4d1cb355dff3c67d1856efe5d'
    offset = 0x774b
    if not isinstance(source, bytes) or hashlib.sha256(source).hexdigest() != expected:
        raise ValueError('exact admitted countrycode-fixed OS4 BootControl required')
    # keystore_a/b do not exist on this installation. Keep all 55 entries,
    # their widths, the transaction code, and the existing countrycode fix.
    if source[offset:offset + 72] != b'keystore' + bytes(64):
        raise ValueError('admitted unused fixed-width keystore entry changed')
    return source[:offset] + b'vbmeta_system' + bytes(59) + source[offset + 72:]
