# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Fixed-product normal Android storage policy preparation; no installation.

The original compiler assertions deliberately enumerate known storage domains.
A new domain must be admitted explicitly to those sets, independently of its
actual allow rules. Only that new domain is excluded; all original subjects,
assertions, and runtime rules retain their meaning. The exact source pin is
mandatory and the original bytes are never written by this pure adapter.
"""
from __future__ import annotations

import hashlib

PLATFORM_SHA256 = '10af1acc4f2edc83fe78005e2f40f7a64136df7e435e12f5eeceedc9926fa64f'
ANCHORS = (
    b'(typeattributeset base_typeattr_414 (and (domain ) (not (apexd init kernel ueventd vold ))))',
    b'(typeattributeset base_typeattr_458 (and (domain ) (not (appdomain coredomain vendor_executes_system_violators vendor_init ))))',
    b'(typeattributeset base_typeattr_494 (and (domain ) (not (dumpstate system_server vold storaged ))))',
    b'(typeattributeset base_typeattr_512 (and (domain ) (not (apexd init kernel recovery update_engine vold zygote dexopt_chroot_setup ))))',
)


def prepare_platform(original: bytes) -> tuple[bytes, dict]:
    """Return a fixed OS4 copy admitting only the new storage service role.

    This is not an allow grant, generic neverallow repair, policy compiler,
    phone operation, or authorization. Actual appended policy and unchanged
    stock assertion diagnostics must be checked separately before packaging.
    """
    if not isinstance(original, bytes) or hashlib.sha256(original).hexdigest() != PLATFORM_SHA256:
        raise ValueError('fixed original OS4 platform CIL required')
    if any(original.count(anchor) != 1 for anchor in ANCHORS):
        raise ValueError('unique original storage assertion-set anchors required')
    candidate = original
    changes = []
    for anchor in ANCHORS:
        replacement = anchor[:-4] + b'vendor_multios_thin ))))'
        candidate = candidate.replace(anchor, replacement, 1)
        changes.append(dict(attribute=anchor.split()[1].decode('ascii'),
                            original=anchor.decode('ascii'), candidate=replacement.decode('ascii'),
                            excluded_domain='vendor_multios_thin'))
    return candidate, dict(kind='offline-fixed-storage-domain-assertion-exceptions',
                           original_sha256=PLATFORM_SHA256,
                           candidate_sha256=hashlib.sha256(candidate).hexdigest(),
                           changes=changes, deployable=False)
