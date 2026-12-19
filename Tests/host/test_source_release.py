# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Offline release checks. No phone, proprietary fixtures or kernel tree required."""
import contextlib
import io
from pathlib import Path
import tempfile
import unittest
import zipfile

from MultiOS.deployment.bootcontrol_countrycode import patch_shipped_bootcontrol
from MultiOS.deployment.gatekeeper_isolation_policy import patch_shipped_gatekeeper
from MultiOS.deployment.startup_payload import unique_object
from MultiOS.slot_manager import build_ksu_module as module
from unittest.mock import patch


class ReleaseTests(unittest.TestCase):
    def test_unknown_vendor_inputs_rejected(self):
        for transform in (patch_shipped_bootcontrol, patch_shipped_gatekeeper):
            for slot in ('a', 'b', 'unknown'):
                with self.subTest(transform=transform.__name__, slot=slot):
                    with self.assertRaises(ValueError):
                        transform(b'not a vendor binary', slot)

    def test_ambiguous_profile_rejected(self):
        with self.assertRaises(ValueError):
            unique_object([('slot', 'a'), ('slot', 'b')])

    def test_module_pins_and_packaging(self):
        with tempfile.TemporaryDirectory() as temp, patch.object(module, 'OUT', Path(temp)):
            with contextlib.redirect_stdout(io.StringIO()):
                module.build()
            archive, = Path(temp).glob('*.zip')
            with zipfile.ZipFile(archive) as z:
                self.assertIsNone(z.testzip())
                self.assertEqual(set(z.namelist()), {
                    'module.prop', 'customize.sh', 'action.sh', 'switchctl.sh',
                    'lib/bootcontrol.sh', 'webroot/index.html', 'webroot/kernelsu.js',
                    'webroot/main.js', 'webroot/style.css', 'third_party/NOTICE.md',
                    'third_party/LICENSE.Apache-2.0', 'third_party/sources.json',
                    'third_party/IBootControl.aidl',
                })
                self.assertTrue((z.getinfo('switchctl.sh').external_attr >> 16) & 0o111)
