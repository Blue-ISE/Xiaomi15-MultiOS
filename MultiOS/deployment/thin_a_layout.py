# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Deterministic, offline Thin A geometry proposals. No device executor.

GPT structural validation uses the existing P21 native implementation, compiled
from this checkout by an explicitly selected host compiler. Proposals contain
table bytes for review but no flashable GPT image or execution commands.
"""
from __future__ import annotations

import argparse
import atexit
import ctypes as C
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import uuid
import zlib

ROOT = Path(__file__).resolve().parents[2]
NATIVE = ROOT/'MultiOS/storage/native'
LIMIT = 2**63-1
CAPACITIES = ('super_bytes','super_gap_bytes','pool_data_bytes',
              'thin_metadata_bytes','backup_bytes','metadata2_bytes','tail_reserve_bytes')


def sha(raw):
    return hashlib.sha256(raw).hexdigest()


class Partition(C.Structure):
    _fields_ = [('start512',C.c_uint64),('sectors512',C.c_uint64),
                ('attributes',C.c_uint64),('type_guid',C.c_ubyte*16),
                ('unique_guid',C.c_ubyte*16),('name_utf16le',C.c_ubyte*72)]


class Layout(C.Structure):
    _fields_ = [('disk_bytes',C.c_uint64),('logical_bytes',C.c_uint32),
                ('count',C.c_uint32),('disk_guid',C.c_ubyte*16),
                ('partitions',Partition*256)]


class View(C.Structure):
    _fields_ = [('disk_bytes',C.c_uint64),('logical_bytes',C.c_uint32)] + [
        (name,C.c_void_p) for name in ('mbr','primary','backup','primary_entries','backup_entries')] + [
        (name,C.c_size_t) for name in ('mbr_bytes','primary_bytes','backup_bytes','primary_entry_bytes','backup_entry_bytes')]


class NativeGPT:
    """Host-only bridge to gpt_identity.c; never accepts an arbitrary library."""
    def __init__(self, compiler):
        if not compiler:
            raise ValueError('explicit working host C compiler required')
        self._tmp = tempfile.TemporaryDirectory(prefix='multios-gpt-')
        import os
        library = Path(self._tmp.name)/('gpt.dll' if os.name=='nt' else 'gpt.so')
        result = subprocess.run([str(compiler),'-std=c11','-O2','-Wall','-Wextra','-Werror',
                                 '-shared','-fPIC',str(NATIVE/'gpt_identity.c'),'-o',str(library)],
                                capture_output=True,text=True,timeout=60)
        if result.returncode:
            raise ValueError('native GPT build failed: '+result.stderr)
        self.source_hashes = {str(p.relative_to(ROOT)):sha(p.read_bytes())
                              for p in (NATIVE/'gpt_identity.c',NATIVE/'gpt_identity.h')}
        self.library = C.CDLL(str(library))
        self.validate_fn = self.library.multios_gpt_validate
        self.validate_fn.argtypes = [C.POINTER(View),C.POINTER(Layout),C.c_char_p,C.c_size_t]
        self.validate_fn.restype = C.c_int
        atexit.register(self.close)

    def close(self):
        if getattr(self,'library',None) is not None:
            import _ctypes
            import os
            handle=self.library._handle
            self.validate_fn=None; self.library=None
            if os.name=='nt': _ctypes.FreeLibrary(handle)
            else: _ctypes.dlclose(handle)
        self._tmp.cleanup()

    def validate(self, disk_bytes, block, mbr, primary, backup, entries, backup_entries):
        buffers = [C.create_string_buffer(x,len(x)) for x in (mbr,primary,backup,entries,backup_entries)]
        view = View(disk_bytes,block,*[C.cast(x,C.c_void_p) for x in buffers],
                    *[len(x) for x in (mbr,primary,backup,entries,backup_entries)])
        result = Layout(); why = C.create_string_buffer(256)
        if self.validate_fn(C.byref(view),C.byref(result),why,len(why)):
            raise ValueError(why.value.decode())
        return result


@dataclass(frozen=True)
class Snapshot:
    disk_bytes: int
    block: int
    identity: dict
    mbr: bytes
    primary: bytes
    backup: bytes
    table: bytes
    backup_table: bytes
    input_hashes: dict


def load_snapshot(root, stable_path, ufs_file, expected_hashes, native):
    """Bind exact saved buffers to separately pinned hashes and raw UFS identity.

    Hashes pin a reviewed observation; they do not authenticate hardware or grant
    a current write lease. Drive letters/dev_t are observation labels only.
    """
    root = Path(root).resolve()
    used = {}
    def read(relative):
        path = (root/relative).resolve()
        if not path.is_relative_to(root) or not path.is_file():
            raise ValueError('input must be an ordinary file inside snapshot')
        raw = path.read_bytes(); digest = sha(raw)
        if expected_hashes.get(relative) != digest:
            raise ValueError('exact input SHA256 required: '+relative)
        used[relative] = dict(bytes=len(raw),sha256=digest)
        return raw
    geometry = json.loads(read('geometry.json'))
    matching = [(disk,g) for disk,g in geometry.items() if g.get('device_path')==stable_path]
    if len(matching)!=1 or not re.fullmatch(r'sd[a-z]',matching[0][0]):
        raise ValueError('unique stable UFS LUN path required')
    disk,g = matching[0]; size=g['bytes']; block=g['logical_block_bytes']
    if type(size) is not int or type(block) is not int or size<=0 or size>LIMIT or block not in (512,4096) or size%block:
        raise ValueError('bounded exact disk geometry required')
    rows = read(ufs_file).splitlines()
    while rows and not rows[-1]: rows.pop()
    if rows and rows[-1].startswith(b'__P16_RC:'):
        if rows.pop()!=b'__P16_RC:0':
            raise ValueError('recorded remote UFS identity command failed')
        while rows and not rows[-1]: rows.pop()
    if not rows or len(rows)%6:
        raise ValueError('complete six-line raw UFS identity records required')
    identities=[]
    for i in range(0,len(rows),6):
        if not rows[i].startswith(b'DISK:/sys/class/block/'):
            raise ValueError('raw UFS identity record malformed')
        if rows[i+1].decode('ascii')==stable_path:
            identities.append(rows[i:i+6])
    if len(identities)!=1:
        raise ValueError('unique raw UFS identity required')
    observed=identities[0]; wwid=observed[5]
    lun_match = re.fullmatch(r'/sys/devices/platform/soc/[^/]+\.ufshc/host[0-9]+/target[0-9]+:0:0/[0-9]+:0:0:([0-7])',stable_path)
    if not lun_match or not wwid or len(wwid)>255 or any(c<32 or c>126 for c in wwid) or not wwid.startswith((b't10.',b'naa.',b'eui.')):
        raise ValueError('UFS LUN path and WWID required')
    if int(observed[3])*512!=size or int(observed[4])!=block:
        raise ValueError('raw UFS geometry disagrees with backup')
    head=read(f'gpt/{disk}-primary-window.bin'); tail=read(f'gpt/{disk}-secondary-window.bin')
    if len(head)!=1024**2 or len(tail)!=1024**2 or size<2*1024**2:
        raise ValueError('complete nonoverlapping 1MiB GPT windows required')
    primary=head[block:2*block]; backup=tail[-block:]
    def table(raw,window,offset):
        at,count,entry_size=struct.unpack_from('<QII',raw,72)
        count_bytes=count*entry_size; start=at*block-offset
        if entry_size!=128 or not 1<=count<=256 or start<0 or start+count_bytes>len(window):
            raise ValueError('bounded GPT table required')
        return window[start:start+count_bytes]
    entries=table(primary,head,0); backup_entries=table(backup,tail,size-len(tail))
    native.validate(size,block,head[:block],primary,backup,entries,backup_entries)
    identity=dict(stable_device_path=stable_path,lun=int(lun_match[1]),
                  canonical_wwid=wwid.decode('ascii'),wwid_hex=wwid.hex(),wwid_sha256=sha(wwid),disk_guid_hex=primary[56:72].hex(),
                  disk_bytes=size,logical_block_bytes=block)
    return Snapshot(size,block,identity,head[:block],primary,backup,entries,backup_entries,used)


def _table_headers(source, table, native):
    def header(old):
        raw = bytearray(old)
        struct.pack_into('<I', raw, 88, zlib.crc32(table))
        struct.pack_into('<I', raw, 16, 0)
        struct.pack_into('<I', raw, 16, zlib.crc32(raw[:92]))
        return bytes(raw)
    primary, backup = header(source.primary), header(source.backup)
    native.validate(source.disk_bytes, source.block, source.mbr, primary, backup,
                    bytes(table), bytes(table))
    return primary, backup


def propose_super_growth(source, super_bytes, native):
    """Offline super-only growth inside an installed layout's existing gap.

    Every other GPT entry, including all Thin roles and vendor unused entries,
    stays byte-identical. This neither allocates LP extents nor writes a device.
    """
    native.validate(source.disk_bytes, source.block, source.mbr, source.primary,
                    source.backup, source.table, source.backup_table)
    if (type(super_bytes) is not int or not 0 < super_bytes <= LIMIT or
            super_bytes % (1024**2)):
        raise ValueError('explicit bounded whole-MiB super capacity required')
    active = {}
    for i in range(len(source.table)//128):
        raw = source.table[i*128:(i+1)*128]
        if raw[:16] == bytes(16):
            continue
        name = raw[56:128].decode('utf-16le').rstrip('\0')
        if name in active:
            raise ValueError('ambiguous existing GPT labels')
        active[name] = (i, *struct.unpack_from('<QQ', raw, 32))
    required = {'super', 'multios_pool_data', 'multios_thin_meta', 'metadata2'}
    if not required.issubset(active) or 'userdata' in active:
        raise ValueError('installed Thin pool and independent metadata2 layout required')
    index, start, end = active['super']
    new_end = start + super_bytes//source.block - 1
    if new_end <= end:
        raise ValueError('super growth must be strictly larger; shrinking is forbidden')
    following = [begin for _, begin, _ in active.values() if begin > start]
    limit = min(following) if following else struct.unpack_from('<Q', source.primary, 48)[0] + 1
    if new_end >= limit:
        raise ValueError('super growth crosses the existing free gap; preserve every partition')
    table = bytearray(source.table)
    struct.pack_into('<Q', table, index*128+40, new_end)
    primary, backup = _table_headers(source, table, native)
    return dict(schema=1, kind='offline-existing-thin-super-growth', deployable=False,
        identity=source.identity, input_hashes=source.input_hashes,
        validator_sources=native.source_hashes, changed_gpt_indices=[index],
        preserved_entry_indices=[i for i in range(len(table)//128) if i != index],
        super=dict(index=index, start_lba=start, original_end_lba=end, end_lba=new_end,
                   bytes=super_bytes, remaining_gap_bytes=(limit-new_end-1)*source.block),
        original_table_sha256=sha(source.table), proposed_table_sha256=sha(table),
        proposed_table_hex=table.hex(), proposed_primary_hex=primary.hex(),
        proposed_backup_hex=backup.hex(), requires_data_recreation=False,
        thin_volumes_to_create=[], lp_plan_required=True,
        blockers=['A LP extent preservation and B allocation',
                  'current hardware identity and exclusive maintenance transaction',
                  'matched GPT/LP rollback and rescue plan'])


def propose(source, capacities, native):
    """Allocate only explicit replacement of final userdata, with optional super growth.

    Every capacity is explicit. An unchanged existing super must still be passed
    exactly. backup_bytes=0 explicitly omits the local Backup partition.
    """
    native.validate(source.disk_bytes,source.block,source.mbr,source.primary,source.backup,
                    source.table,source.backup_table)
    if set(capacities)!=set(CAPACITIES):
        raise ValueError('all seven capacity parameters required; unknown keys rejected')
    for name in CAPACITIES:
        value=capacities[name]
        if type(value) is not int or value<0 or value>LIMIT or value%4096 or (value==0 and name not in ('super_gap_bytes','tail_reserve_bytes','backup_bytes')):
            raise ValueError('explicit aligned bounded capacity required: '+name)
    block=source.block; table=bytearray(source.table); count=len(table)//128
    active={}; raw_entries=[source.table[i*128:(i+1)*128] for i in range(count)]
    for i,raw in enumerate(raw_entries):
        if raw[:16]==bytes(16): continue
        name=raw[56:128].decode('utf-16le').rstrip('\0')
        if name in active: raise ValueError('ambiguous existing GPT labels')
        start,end=struct.unpack_from('<QQ',raw,32)
        active[name]=(i,start,end,raw)
    if 'super' not in active or 'userdata' not in active:
        raise ValueError('existing super and userdata required')
    if any(name in active for name in ('multios_pool_data','multios_thin_meta','multios_backup','metadata2')):
        raise ValueError('new role name already occupied')
    si,ss,se,sraw=active['super']; ui,us,ue,uraw=active['userdata']
    last=struct.unpack_from('<Q',source.primary,48)[0]
    if se+1!=us or ue!=last:
        raise ValueError('only contiguous super then final userdata replacement is supported')
    if capacities['super_bytes']<(se-ss+1)*block:
        raise ValueError('super shrinking would consume existing extents')
    new_super_end=ss+capacities['super_bytes']//block-1
    cursor=new_super_end+1+capacities['super_gap_bytes']//block
    if new_super_end>ue or cursor>ue:
        raise ValueError('super expansion exceeds explicit userdata replacement boundary')
    # Allocate only entirely zero entries. Vendor NULL-type last_parti stays exact.
    empty=[i for i,raw in enumerate(raw_entries) if raw==bytes(128)]
    local_backup=capacities['backup_bytes']!=0
    if len(empty)<(3 if local_backup else 2):
        raise ValueError('enough clean unused GPT entries required')
    roles={}; changed={ui}
    if new_super_end!=se:
        struct.pack_into('<Q',table,si*128+40,new_super_end); changed.add(si)
    namespace=uuid.UUID(bytes_le=source.primary[56:72])
    mapping=[('pool_data','multios_pool_data',ui),('thin_metadata','multios_thin_meta',empty[0])]
    if local_backup:mapping.append(('backup','multios_backup',empty[1]))
    mapping.append(('metadata2','metadata2',empty[2 if local_backup else 1]))
    kind=uuid.UUID('0fc63daf-8483-4772-8e79-3d69d8477de4').bytes_le
    for role,name,index in mapping:
        amount=capacities[role+'_bytes']; sectors=amount//block; end=cursor+sectors-1
        if cursor<us or end>ue or (cursor*block)%4096 or amount>LIMIT-cursor*block:
            raise ValueError('role exceeds explicit userdata replacement boundary')
        unique=uuid.uuid5(namespace,sha(source.table)+':'+name).bytes_le
        raw=struct.pack('<16s16sQQQ72s',kind,unique,cursor,end,0,name.encode('utf-16le'))
        table[index*128:(index+1)*128]=raw; changed.add(index)
        roles[role]=dict(name=name,index=index,start_lba=cursor,end_lba=end,
                         start_bytes=cursor*block,bytes=amount,type_guid_hex=kind.hex(),
                         unique_guid_hex=unique.hex(),attributes=0)
        cursor=end+1
    if (ue+1-cursor)*block<capacities['tail_reserve_bytes']:
        raise ValueError('capacity plus explicit reserve exceeds userdata boundary')
    # Reuse P21 for the proposed table as well, after updating only CRC/header fields.
    primary, backup = _table_headers(source, table, native)
    return dict(schema=1,kind='offline-thin-a-layout-proposal',deployable=False,
                identity=source.identity,input_hashes=source.input_hashes,
                validator_sources=native.source_hashes,capacities_bytes=dict(capacities),
                replaced_userdata=dict(index=ui,start_lba=us,end_lba=ue,original_entry_hex=uraw.hex()),
                super=dict(index=si,start_lba=ss,end_lba=new_super_end,original_end_lba=se),
                roles=roles,preserved_entry_indices=[i for i in range(count) if i not in changed],
                original_table_sha256=sha(source.table),proposed_table_sha256=sha(table),
                proposed_table_hex=table.hex(),unused_tail_bytes=(ue+1-cursor)*block,
                future_b=dict(metadata2_reserved=True,thin_lv_created=False,android_images_deployed=False,
                              lv_virtual_bytes=capacities['pool_data_bytes'] if not local_backup else None),
                backup_policy='local-independent' if local_backup else 'external-computer',
                lv_capacity_policy='explicit-quota' if local_backup else 'shared-pool',
                android_available_space_policy='physical-pool-free',
                thin_volumes_to_create=['A'],
                lv_a_virtual_bytes=None if local_backup else capacities['pool_data_bytes'],
                lv_capacity_policy_required=local_backup,
                lp_plan_required=True,requires_data_recreation=True,
                blockers=['explicit capacity approval','future B LP extent reservation and A extent preservation',
                          *(['independent Backup filesystem and capacity acceptance'] if local_backup else []),
                          'current hardware identity and exclusive maintenance transaction',
                          'Android FBE and production activation acceptance','separate flash authorization'])


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--snapshot',required=True);parser.add_argument('--stable-path',required=True)
    parser.add_argument('--ufs-file',required=True);parser.add_argument('--pinned-hashes',required=True)
    parser.add_argument('--capacities',required=True);parser.add_argument('--compiler',required=True)
    parser.add_argument('--output',required=True)
    args=parser.parse_args()
    native=NativeGPT(args.compiler)
    source=load_snapshot(args.snapshot,args.stable_path,args.ufs_file,
                         json.loads(Path(args.pinned_hashes).read_text()),native)
    result=propose(source,json.loads(Path(args.capacities).read_text()),native)
    with Path(args.output).open('x',encoding='utf-8') as stream:
        json.dump(result,stream,ensure_ascii=False,indent=2);stream.write('\n')


if __name__=='__main__': main()
