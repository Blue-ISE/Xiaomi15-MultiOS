# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Source-bound minimal vendor gate proposal; no flash/deployment entry point."""
import hashlib
import unittest

from MultiOS.deployment import init_gate


class InitGateCandidateTests(unittest.TestCase):
    SOURCE = (b'on fs\n    mount_all /vendor/etc/fstab.qcom --early\n\n'
              b'on late-fs\n    #exec_start wait_for_keymaster\n'
              b'    mount_all /vendor/etc/fstab.qcom --late\n\non post-fs-data\n    chmod 0666 /dev/migt\n')

    def test_only_late_mount_prefix_changes_and_services_are_separate(self):
        result = init_gate.build_candidate(self.SOURCE, hashlib.sha256(self.SOURCE).hexdigest())
        self.assertEqual(result['target_rc'].replace(init_gate.GATE_PREFIX, b'', 1), self.SOURCE)
        self.assertFalse(result['manifest']['deployable'])
        for forbidden in (b'create_thin', b'mkfs', b'init-empty', b'format ', b'/dev/block/by-name/userdata'):
            self.assertNotIn(forbidden, result['target_rc'] + result['service_rc'])
        self.assertNotIn(b'reboot_on_failure reboot,recovery', result['service_rc'])
        self.assertEqual(result['manifest']['failure_reboot_target'],'bootloader')
        self.assertIn('UFS provider', ' '.join(result['manifest']['blocked_by']))

    def test_wrong_source_or_ambiguous_mount_refused(self):
        for source in (self.SOURCE + b'changed', self.SOURCE.replace(b'--late', b'--early'),
                       self.SOURCE + self.SOURCE, self.SOURCE.replace(b'\n', b'\r\n')):
            with self.subTest(source=source), self.assertRaises(ValueError):
                init_gate.build_candidate(source, hashlib.sha256(self.SOURCE).hexdigest())
        with self.assertRaises(ValueError):
            init_gate.build_candidate(self.SOURCE + self.SOURCE, hashlib.sha256(self.SOURCE + self.SOURCE).hexdigest())

    def test_bounded_reader_precedes_property_wait_and_has_failure_exit(self):
        prefix=init_gate.GATE_PREFIX
        self.assertLess(prefix.index(b'exec_start vendor.multios-ready-a'),prefix.index(b'wait_for_prop'))
        self.assertIn(b'service vendor.multios-ready-a /vendor/bin/multios-thin-ready-a',init_gate.SERVICE)
        self.assertEqual(init_gate.SERVICE.count(b'reboot_on_failure reboot,bootloader'),2)
        self.assertIn(b'timeout_period 7',init_gate.SERVICE)

    def test_observer_service_cannot_request_activation_writer_domain(self):
        result=init_gate.build_candidate(self.SOURCE,hashlib.sha256(self.SOURCE).hexdigest())
        services={block.splitlines()[0].split()[0]:block for block in result['service_rc'].split(b'\nservice ')[1:]}
        reader=services[b'vendor.multios-ready-a']
        activator=services[b'vendor.multios-thin-a']
        self.assertIn(b'seclabel u:r:vendor_multios_ready:s0\n',reader)
        self.assertNotIn(b'u:r:vendor_multios_thin:s0',reader)
        self.assertIn(b'seclabel u:r:vendor_multios_thin:s0\n',activator)


if __name__ == '__main__':
    unittest.main()
