# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Offline textual proposal only. No executable installation or phone writes."""
import hashlib
import re


GATE_PREFIX = (b'    exec_start vendor.multios-thin-a\n'
               b'    exec_start vendor.multios-ready-a\n'
               b'    wait_for_prop vendor.multios.a.ready 1\n')
ANCHOR = (b'on late-fs\n    #exec_start wait_for_keymaster\n'
          b'    mount_all /vendor/etc/fstab.qcom --late\n')
# Recovery returns before clearing the action queue when its BCB write fails.
# The stock bootloader path continues shutdown even when that write fails.
FAILURE_REBOOT_TARGET = 'bootloader'
SERVICE = b'''# Draft: requires a real UFS provider, notifier and dedicated enforcing policy.
service vendor.multios-thin-a /vendor/bin/multios-thin-activate-a
    user root
    group root
    disabled
    oneshot
    timeout_period 30
    seclabel u:r:vendor_multios_thin:s0
    reboot_on_failure reboot,@FAILURE_TARGET@

service vendor.multios-ready-a /vendor/bin/multios-thin-ready-a
    user root
    group root
    disabled
    oneshot
    timeout_period 7
    seclabel u:r:vendor_multios_ready:s0
    reboot_on_failure reboot,@FAILURE_TARGET@
'''.replace(b'@FAILURE_TARGET@', FAILURE_REBOOT_TARGET.encode('ascii'))


def build_candidate(source, expected_sha256):
    if (not isinstance(source, bytes) or not isinstance(expected_sha256, str) or
            not re.fullmatch('[0-9a-f]{64}', expected_sha256) or
            hashlib.sha256(source).hexdigest() != expected_sha256 or
            b'\r' in source or source.count(ANCHOR) != 1 or
            source.count(b'    mount_all /vendor/etc/fstab.qcom --late\n') != 1 or
            b'vendor.multios' in source):
        raise ValueError('exact known original vendor late-fs layout required')
    anchor = ANCHOR.replace(b'    mount_all ', GATE_PREFIX + b'    mount_all ', 1)
    target = source.replace(ANCHOR, anchor, 1)
    return dict(target_rc=target, service_rc=SERVICE,
                manifest=dict(schema=2, deployable=False, failure_reboot_target=FAILURE_REBOOT_TARGET,
                              source_sha256=expected_sha256,
                              target_sha256=hashlib.sha256(target).hexdigest(),
                              service_sha256=hashlib.sha256(SERVICE).hexdigest(),
                              blocked_by=['UFS provider and exact existing-pool identity',
                                          'dedicated SELinux domain, labels and property ownership',
                                          'effective fstab and MiPatch ordering',
                                          'original FBE/wrapped-key and independent Recovery',
                                          'physical bootloader failure exit and independent Recovery reachability',
                                          'AVB and physical-device acceptance']))
