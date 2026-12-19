# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

import unittest

from MultiOS.deployment.stock_ab_reuse_policy import disable_stock_ab_reuse


CALL = b'    exec - root -- /system/bin/vdc AB reuse\n'
SOURCE = (b'# MIUI ADD: FileSystem_ABReuse\n'
          b'on boot && property:persist.sys.stability.abreuse_status=on\n' + CALL +
          b'on property:persist.sys.stability.abreuse_status=on && property:persist.sys.abreuse.otastatus=ota_complete\n' + CALL +
          b'on property:persist.sys.stability.abreuse_status=on && property:persist.sys.abreuse.otastatus=ota_start\n' + CALL +
          b'on property:persist.sys.abreuse.abstatus=yes && property:persist.sys.stability.abreuse_status=off\n' + CALL +
          b'# END FileSystem_ABReuse\n')


class StockABReusePolicyTests(unittest.TestCase):
    def test_disables_every_stock_reuse_trigger(self):
        result = disable_stock_ab_reuse(SOURCE)
        active = [line.strip() for line in result.splitlines()
                  if line.strip() and not line.lstrip().startswith(b'#')]
        self.assertFalse(any(b'vdc AB reuse' in line for line in active))
        self.assertEqual([line for line in active if line.startswith(b'on ')],
                         [line.strip() for line in SOURCE.splitlines() if line.startswith(b'on ')])

    def test_preserves_unrelated_vdc_and_init_actions(self):
        extra = b'on post-fs-data\n    exec - root -- /system/bin/vdc checkpoint needsCheckpoint\n'
        self.assertTrue(disable_stock_ab_reuse(SOURCE + extra).endswith(extra))

    def test_rejects_drift_or_ambiguous_input(self):
        for source in (SOURCE.replace(CALL, b'', 1), SOURCE + CALL,
                       SOURCE.replace(b'AB reuse', b'AB reuse extra', 1), SOURCE + b'\x00', 'text'):
            with self.subTest(source=source), self.assertRaises(ValueError):
                disable_stock_ab_reuse(source)


if __name__ == '__main__':
    unittest.main()
