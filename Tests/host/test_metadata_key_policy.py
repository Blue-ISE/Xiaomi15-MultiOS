# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

import unittest

from MultiOS.deployment.metadata_key_policy import disable_global_key_cleanup


class MetadataKeyPolicyTests(unittest.TestCase):
    def test_replaces_only_the_cleanup_switch(self):
        source = (b'# vendor properties\r\nro.crypto.volume.filenames_mode=aes-256-cts\r\n'
                  b'ro.crypto.metadata_init_delete_all_keys.enabled=true\r\nother=1\r\n')
        result = disable_global_key_cleanup(source)
        self.assertEqual(result, source.replace(b'enabled=true', b'enabled=false'))

    def test_missing_switch_gets_explicit_false(self):
        source = b'other=1'
        self.assertEqual(disable_global_key_cleanup(source), source +
                         b'\nro.crypto.metadata_init_delete_all_keys.enabled=false\n')

    def test_already_false_is_unchanged(self):
        source = b'ro.crypto.metadata_init_delete_all_keys.enabled=false\n'
        self.assertEqual(disable_global_key_cleanup(source), source)

    def test_comments_are_not_properties(self):
        source = b'# ro.crypto.metadata_init_delete_all_keys.enabled=true\n'
        self.assertTrue(disable_global_key_cleanup(source).startswith(source))

    def test_rejects_ambiguous_or_invalid_inputs(self):
        key = b'ro.crypto.metadata_init_delete_all_keys.enabled='
        for source in (key+b'true\n'+key+b'false\n', key+b'yes\n', key+b'true\x00\n', 'text'):
            with self.subTest(source=source), self.assertRaises(ValueError):
                disable_global_key_cleanup(source)


if __name__ == '__main__':
    unittest.main()
