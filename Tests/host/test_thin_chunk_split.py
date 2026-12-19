# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Sector-address equivalence for the bounded existing single-A conversion."""
import copy
import importlib
import unittest
import xml.etree.ElementTree as ET

XML=b'''<superblock uuid="" time="8" transaction="12" flags="0" version="2" data_block_size="4096" nr_data_blocks="16"><device dev_id="1" mapped_blocks="4" transaction="12" creation_time="0" snap_time="0"><range_mapping origin_begin="0" data_begin="9" length="2" time="7"/><single_mapping origin_block="4" data_block="0" time="4"/><single_mapping origin_block="15" data_block="15" time="8"/></device></superblock>'''

def sectors(body):
    root=ET.fromstring(body);chunk=int(root.attrib['data_block_size']);result={}
    for e in root.find('device'):
        a=e.attrib
        origin=int(a['origin_block'] if e.tag=='single_mapping' else a['origin_begin'])
        data=int(a['data_block'] if e.tag=='single_mapping' else a['data_begin'])
        length=1 if e.tag=='single_mapping' else int(a['length'])
        for offset in range(length*chunk):result[origin*chunk+offset]=(data*chunk+offset,int(a['time']))
    return result

class ChunkSplitTests(unittest.TestCase):
    def split(self,body=XML,**options):
        spec=importlib.util.find_spec('MultiOS.deployment.thin_chunk_split')
        self.assertIsNotNone(spec,'existing nonempty single-A XML chunk conversion is missing')
        module=importlib.import_module('MultiOS.deployment.thin_chunk_split')
        return module.halve_dump(body,pool_sectors=65536,virtual_sectors=65536,**options)

    def test_preserves_every_mapped_sector_hole_and_timestamp_without_moving_data(self):
        out,receipt=self.split();root=ET.fromstring(out)
        self.assertEqual(sectors(out),sectors(XML))
        self.assertEqual(root.attrib['data_block_size'],'2048')
        self.assertEqual(root.attrib['nr_data_blocks'],'32')
        self.assertEqual(root.find('device').attrib['mapped_blocks'],'8')
        self.assertEqual(len(root.find('device')),3)
        self.assertEqual(receipt['mapped_bytes'],4*4096*512)
        self.assertFalse(receipt['device_write_allowed'])
        before=ET.fromstring(XML)
        for key in ('uuid','time','transaction','flags','version'):self.assertEqual(root.attrib[key],before.attrib[key])
        for key in ('dev_id','transaction','creation_time','snap_time'):self.assertEqual(root.find('device').attrib[key],before.find('device').attrib[key])

    def test_rejects_existing_contract_failures(self):
        changes=[(b'flags="0"',b'flags="1"'),(b'version="2"',b'version="3"'),
                 (b'data_block_size="4096"',b'data_block_size="2048"'),
                 (b'nr_data_blocks="16"',b'nr_data_blocks="17"'),
                 (b'dev_id="1"',b'dev_id="2"'),(b'mapped_blocks="4"',b'mapped_blocks="5"'),
                 (b'origin_block="4"',b'origin_block="1"'),(b'data_block="0"',b'data_block="9"'),
                 (b'data_block="15"',b'data_block="16"'),(b'time="7"',b'time="9"'),
                 (b'<device ',b'<device unknown="1" '),(b'flags="0"',b'flags="0" metadata_snap="8"')]
        for before,after in changes:
            with self.subTest(after=after),self.assertRaises(ValueError):self.split(XML.replace(before,after))

    def test_rejects_extra_ids_nested_data_entities_and_processing_instructions(self):
        bad=[XML.replace(b'</superblock>',b'<device dev_id="2" mapped_blocks="0" transaction="0" creation_time="0" snap_time="0"/></superblock>'),
             b'<!DOCTYPE superblock [<!ENTITY x "hi">]>'+XML,
             b'<?hidden test?>'+XML,XML.replace(b'</device>',b'<hidden/></device>'),
             XML.replace(b'</device>',b'text</device>'),XML[:-1],XML+XML]
        for body in bad:
            with self.subTest(body=body[:50]),self.assertRaises(ValueError):self.split(body)

    def test_rejects_empty_seed_and_wrong_input_types(self):
        root=ET.fromstring(XML);device=root.find('device');device.clear()
        device.attrib.update(dev_id='1',mapped_blocks='0',transaction='0',creation_time='0',snap_time='0')
        for body in (ET.tostring(root),XML.decode(),bytearray(XML)):
            with self.subTest(kind=type(body)),self.assertRaises(ValueError):self.split(body)
        for options in ({'thin_id':True},{'thin_id':2}):
            with self.subTest(options=options),self.assertRaises(ValueError):self.split(**options)

    def test_rejects_invalid_geometry_and_preserves_input(self):
        spec=importlib.util.find_spec('MultiOS.deployment.thin_chunk_split')
        self.assertIsNotNone(spec,'existing nonempty single-A XML chunk conversion is missing')
        module=importlib.import_module('MultiOS.deployment.thin_chunk_split')
        for geometry in ({'pool_sectors':True,'virtual_sectors':65536},{'pool_sectors':65535,'virtual_sectors':65536},
                         {'pool_sectors':65536,'virtual_sectors':65535},{'pool_sectors':2**46,'virtual_sectors':65536}):
            with self.subTest(geometry=geometry),self.assertRaises(ValueError):module.halve_dump(XML,**geometry)
        before=copy.copy(XML);self.split();self.assertEqual(XML,before)

if __name__=='__main__':unittest.main()
