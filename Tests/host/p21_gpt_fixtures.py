# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Synthetic GPT buffers only; no real disk paths or GPT deployment output."""
import struct
import uuid
import zlib

DISK_BYTES=256*1024*1024
DISK_GUID=uuid.UUID('09090909-1111-4222-8333-444444444444').bytes_le
KIND=uuid.UUID('0fc63daf-8483-4772-8e79-3d69d8477de4').bytes_le

def fixture(sector=4096,count=128):
    total=DISK_BYTES//sector;blocks=(count*128+sector-1)//sector
    table=bytearray(count*128)
    for i,(start,size,label) in enumerate(((2048,32768,'p20_meta'),(34816,196608,'p20_data'),
                                          (231424,65536,'p20_super'),(296960,16384,'p20_backup'))):
        guid=uuid.UUID('11111111-2222-4333-8444-55555555550'+str(i+1)).bytes_le
        scale=sector//512
        table[i*128:(i+1)*128]=struct.pack('<16s16sQQQ72s',KIND,guid,start//scale,(start+size)//scale-1,0,label.encode('utf-16le'))
    def header(current,backup,entries):
        h=bytearray(struct.pack('<8sIIIIQQQQ16sQIII',b'EFI PART',0x10000,92,0,0,current,backup,
            2+blocks,total-blocks-2,DISK_GUID,entries,count,128,zlib.crc32(table)))
        struct.pack_into('<I',h,16,zlib.crc32(h));return h.ljust(sector,b'\0')
    mbr=bytearray(sector);mbr[446:462]=struct.pack('<B3sB3sII',0,b'\0\2\0',0xee,b'\xff'*3,1,0xffffffff)
    mbr[510:512]=b'\x55\xaa'
    return dict(sector=sector,disk_bytes=DISK_BYTES,mbr=mbr,primary=header(1,total-1,2),
                backup=header(total-1,1,total-1-blocks),entries=table,backup_entries=bytearray(table))

def header_crc(h):
    struct.pack_into('<I',h,16,0);struct.pack_into('<I',h,16,zlib.crc32(h[:92]))

def sync_tables(f):
    f['backup_entries'][:]=f['entries']
    for key in ('primary','backup'):
        struct.pack_into('<I',f[key],88,zlib.crc32(f['entries']));header_crc(f[key])

def pack(f):
    return struct.pack('<IQI',f['sector'],f['disk_bytes'],len(f['entries']))+b''.join(bytes(f[k]) for k in ('mbr','primary','backup','entries','backup_entries'))

def cases():
    yield '4kn',fixture(),'ok'
    yield '512',fixture(512),'ok'
    yield '96-entries',fixture(count=96),'ok'
    yield '256-entries',fixture(count=256),'ok'
    f=fixture(count=96)
    for key in ('primary','backup'):
        struct.pack_into('<Q',f[key],40,6);struct.pack_into('<Q',f[key],48,65530)
    struct.pack_into('<Q',f['backup'],72,65531)
    header_crc(f['primary']);header_crc(f['backup']);yield '96-with-gaps',f,'ok'
    f=fixture();f['mbr'][510]=0;yield 'mbr-signature',f,'protective MBR'
    f=fixture();f['mbr'][466]=0x83;yield 'hybrid-mbr',f,'protective MBR'
    f=fixture();f['primary'][0]^=1;yield 'signature',f,'GPT header'
    f=fixture();f['primary'][56]^=1;yield 'header-crc',f,'header CRC'
    f=fixture();f['backup'][56]^=1;yield 'backup-header-crc',f,'header CRC'
    f=fixture();f['entries'][0]^=1;yield 'table-crc',f,'table CRC'
    f=fixture();f['backup_entries'][0]^=1;yield 'backup-table-crc',f,'table CRC'
    for name,offset,value in [('revision',8,0x20000),('header-size',12,96),('reserved',20,1),('entry-size',84,256),('too-many',80,257)]:
        f=fixture();struct.pack_into('<I',f['primary'],offset,value);header_crc(f['primary']);yield name,f,'GPT header'
    for name,offset,value in [('alternate',32,123),('current',24,7),('primary-table-overlap',72,256),('usable-metadata',40,2)]:
        f=fixture();struct.pack_into('<Q',f['primary'],offset,value);header_crc(f['primary']);yield name,f,'GPT geometry'
    f=fixture();struct.pack_into('<Q',f['backup'],72,1);header_crc(f['backup']);yield 'backup-table-overlap',f,'GPT geometry'
    f=fixture();f['backup'][56]^=1;header_crc(f['backup']);yield 'split-disk-guid',f,'GPT copies'
    f=fixture();f['backup_entries'][56]^=1;struct.pack_into('<I',f['backup'],88,zlib.crc32(f['backup_entries']));header_crc(f['backup']);yield 'split-table',f,'GPT copies'
    f=fixture();f['primary'][56:72]=bytes(16);f['backup'][56:72]=bytes(16);header_crc(f['primary']);header_crc(f['backup']);yield 'zero-disk-guid',f,'disk GUID'
    f=fixture();f['entries'][16:32]=bytes(16);sync_tables(f);yield 'zero-part-guid',f,'partition GUID'
    f=fixture();f['entries'][144:160]=f['entries'][16:32];sync_tables(f);yield 'duplicate-guid',f,'partition GUID'
    f=fixture();struct.pack_into('<Q',f['entries'],128+32,256);sync_tables(f);yield 'overlap',f,'overlap'
    f=fixture();struct.pack_into('<Q',f['entries'],32,1);sync_tables(f);yield 'range-before',f,'partition range'
    f=fixture();struct.pack_into('<Q',f['entries'],40,65535);sync_tables(f);yield 'range-after',f,'partition range'
    f=fixture();struct.pack_into('<Q',f['entries'],40,1);sync_tables(f);yield 'range-inverted',f,'partition range'
    f=fixture();f['entries'][4*128+16]=1;sync_tables(f);yield 'dirty-unused',f,'ok'
    f=fixture(count=96)
    f['entries'][81*128:82*128]=struct.pack('<16s16sQQQ72s',bytes(16),DISK_GUID,62500,65530,0x1000000000000000,'last_parti'.encode('utf-16le'))
    sync_tables(f);yield 'vendor-last-parti-unused',f,'ok'
    f=fixture();f['entries'][4*128:5*128]=bytes(16)+f['entries'][16:128]
    sync_tables(f);yield 'unused-overlap-is-not-partition',f,'ok'
    f=fixture();f['entries'][:16]=bytes(16);sync_tables(f);yield 'required-role-marked-unused',f,'role identity'
    f=fixture();f['entries'][4*128+32:4*128+48]=b'\xff'*16;sync_tables(f);yield 'unused-out-of-range-is-not-partition',f,'ok'
    f=fixture();f['backup_entries'][4*128+16]=1
    struct.pack_into('<I',f['backup'],88,zlib.crc32(f['backup_entries']));header_crc(f['backup'])
    yield 'split-unused-table',f,'GPT copies'
    f=fixture();f['entries'][56]=ord('x');sync_tables(f);yield 'wrong-role-label',f,'role identity'
    f=fixture();f['entries'][0]^=1;sync_tables(f);yield 'wrong-role-type',f,'role identity'
    f=fixture();struct.pack_into('<Q',f['entries'],48,1);sync_tables(f);yield 'wrong-role-attrs',f,'role identity'
    f=fixture();struct.pack_into('<Q',f['entries'],32,257);sync_tables(f);yield 'wrong-role-range',f,'role identity'
    f=fixture();f['entries'][35:36]=b'\x7f';sync_tables(f);yield 'changed-entry-bound',f,'partition range'
    f=fixture();f['disk_bytes']-=4096;yield 'wrong-disk-bytes',f,'GPT geometry'
    for name in ('expected-disk-guid','expected-size','expected-sector'):
        yield name,fixture(),'disk identity'
    for name in ('expected-duplicate-role','expected-missing-role','expected-empty-role'):
        yield name,fixture(),'role identity'
    yield 'short-buffer',fixture(),'bounded GPT table'
    yield 'no-primary',fixture(),'bounded GPT buffers'
    f=fixture();struct.pack_into('<Q',f['entries'],2*128+32,256);sync_tables(f);yield 'unmounted-unreferenced-overlap',f,'overlap'
