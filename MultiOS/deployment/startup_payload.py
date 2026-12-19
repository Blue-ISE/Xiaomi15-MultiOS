# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Pinned-layout normal Android Thin A configuration and inert integration files.

Uses the actual production C grammar, existing fstab transformation and init
gate. This writes only new ordinary artifacts, with no device or image writer.
The generated init proposals remain inert until policy/ready/capacity gates are
implemented and accepted; profile compilation is not deployment authorization.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile

from . import android_integration as android
from . import init_gate

def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("duplicate JSON key")
        result[key] = value
    return result


ROOT=Path(__file__).resolve().parents[2]
NATIVE=ROOT/'MultiOS/storage/native'
TARGET_RC_SHA256='1a44225a9c62ec25a4732d545ea3bdd0ed3cbb85244903c084c9b262bbef46b2'
PIXEL_TARGET_RC_SHA256='7f317f8a51a663f6adfdb460fd132cd50dac556351d7916397d37e4d0065ead9'
VOLUME_FIELDS={'config_id','lv_a_virtual_bytes','chunk_sectors','low_water_blocks'}
BLOCKED_GATES=('capacity_enforcement','normal_android_selinux_policy_and_labels',
    'real_ready_notifier_and_bounded_verifier','effective_fstab_after_mipatch',
    'normal_android_vendor_tool_runtime','ufs_fbe_and_android_boot_acceptance',
    'image_packaging_avb_and_separate_flash_authorization')


def sha(raw):return hashlib.sha256(raw).hexdigest()
def digest(value):return isinstance(value,str) and bool(re.fullmatch('[0-9a-f]{64}',value)) and value!='0'*64


class NativeProductionProfile:
    """Compile a tiny host adapter around production_profile.c, never a reparser."""
    def __init__(self,compiler):
        if os.name!='posix' or not compiler:
            raise OSError('explicit Linux host compiler required')
        self.temp=tempfile.TemporaryDirectory(prefix='multios-startup-profile-')
        self.binary=Path(self.temp.name)/'profile-verify'
        files=[ROOT/'MultiOS/startup/native/profile_verify.c',NATIVE/'production_profile.c',NATIVE/'txn_hash.c']
        inputs=files+list(sorted(NATIVE.glob('*.h')))+[
            ROOT/'MultiOS/recovery/native/thin_core.h',ROOT/'MultiOS/recovery/native/thin_profile.h']
        self.sources={str(p.relative_to(ROOT)):sha(p.read_bytes()) for p in inputs if p.is_file()}
        command=[str(compiler),'-std=c11','-O2','-Wall','-Wextra','-Werror','-I',str(NATIVE),
                 *(str(p) for p in files),'-o',str(self.binary)]
        result=subprocess.run(command,capture_output=True,timeout=60)
        if result.returncode:
            self.close();raise ValueError('native production grammar build failed: '+result.stderr.decode(errors='replace'))
        self.build=dict(argv=command,returncode=result.returncode,binary_sha256=sha(self.binary.read_bytes()))

    def close(self):
        if getattr(self,'temp',None) is not None:self.temp.cleanup();self.temp=None

    def verify(self,profile):
        for name,expected in self.sources.items():
            if sha((ROOT/name).read_bytes())!=expected:raise ValueError('native grammar source changed during generation')
        result=subprocess.run([str(self.binary)],input=profile,capture_output=True,timeout=10)
        if result.returncode:raise ValueError('native production profile rejected: '+result.stderr.decode(errors='replace').strip())
        if result.stdout!=sha(profile).encode()+b'\n':raise ValueError('native profile digest/readback differs')
        return dict(returncode=0,profile_sha256=sha(profile),binary_sha256=self.build['binary_sha256'],sources=self.sources)


def compile_profile(layout_raw,layout_sha256,volumes,tool_sha256,verifier):
    """Independent reviewed layout hash and explicit A quota are mandatory.

    A layout hash pins bytes supplied by the trusted installer; it does not
    authenticate live hardware or authorize GPT installation. No device number,
    custom pathname, ready flag or initialization request enters the grammar.
    """
    if not isinstance(layout_raw,bytes) or len(layout_raw)>1024**2 or not digest(layout_sha256) or sha(layout_raw)!=layout_sha256:
        raise ValueError('independently pinned bounded layout bytes required')
    layout=json.loads(layout_raw,object_pairs_hook=unique_object)
    if (not isinstance(layout,dict) or type(layout.get('schema')) is not int or layout['schema']!=1 or
        layout.get('kind')!='offline-thin-a-layout-proposal' or layout.get('thin_volumes_to_create')!=['A']):
        raise ValueError('known single-A layout proposal required')
    if (not isinstance(volumes,dict) or set(volumes)!=VOLUME_FIELDS or
        any(type(volumes[k]) is not int or volumes[k]<=0 for k in VOLUME_FIELDS-{'config_id'}) or
        not isinstance(volumes['config_id'],str) or not digest(tool_sha256)):
        raise ValueError('explicit independent A capacity/chunk/watermark/config UUID and tool digest required')
    identity=layout.get('identity');roles=layout.get('roles')
    external=layout.get('backup_policy')=='external-computer'
    expected_roles={'thin_metadata','pool_data','metadata2'} if external else {'thin_metadata','pool_data','backup','metadata2'}
    if (not isinstance(identity,dict) or not isinstance(roles,dict) or
        set(roles)!=expected_roles or (external and layout.get('lv_capacity_policy')!='shared-pool') or
        any(type(identity.get(k)) is not int for k in ('lun','disk_bytes','logical_block_bytes')) or
        not 0<=identity['lun']<=7):
        raise ValueError('complete stable UFS identity and explicit physical role contract required')
    table=bytes.fromhex(layout['proposed_table_hex'])
    if not table or len(table)%128 or len(table)>256*128 or sha(table)!=layout['proposed_table_sha256']:
        raise ValueError('exact proposed GPT table required')
    wwid=identity['canonical_wwid'].encode('ascii')
    if (wwid.hex()!=identity['wwid_hex'] or sha(wwid)!=identity['wwid_sha256'] or
        not 1<=len(wwid)<=255 or any(c<32 or c>126 for c in wwid)):
        raise ValueError('exact printable raw WWID bytes required')
    logical=identity['logical_block_bytes']
    if type(logical) is not int or logical not in (512,4096):raise ValueError('known GPT logical sector required')
    values=dict(schema=2 if external else 1,config_id=volumes['config_id'],tool_sha256=tool_sha256,
        wwid=identity['canonical_wwid'],lun=identity['lun'],disk_bytes=identity['disk_bytes'],
        logical_bytes=logical,disk_guid=identity['disk_guid_hex'])
    for destination,source in (('metadata','thin_metadata'),('data','pool_data'),('backup','backup')):
        if source=='backup' and external:continue
        role=roles[source]
        expected_name={'thin_metadata':'multios_thin_meta','pool_data':'multios_pool_data','backup':'multios_backup'}[source]
        if (not isinstance(role,dict) or role.get('name')!=expected_name or
            any(type(role[k]) is not int or role[k]<0 for k in ('index','start_bytes','bytes','start_lba','end_lba','attributes')) or
            not 0<=role['index']<len(table)//128 or not role['bytes'] or role['bytes']%logical or
            role['start_bytes']!=role['start_lba']*logical or
            role['bytes']!=(role['end_lba']+1-role['start_lba'])*logical):
            raise ValueError('role byte/LBA geometry differs')
        entry=table[role['index']*128:(role['index']+1)*128]
        expected=struct.pack('<16s16sQQQ72s',bytes.fromhex(role['type_guid_hex']),bytes.fromhex(role['unique_guid_hex']),
            role['start_lba'],role['end_lba'],role['attributes'],role['name'].encode('utf-16le'))
        if entry!=expected:raise ValueError('role fields differ from pinned GPT table')
        fields=dict(start512=role['start_bytes']//512,sectors512=role['bytes']//512,attributes=role['attributes'],
            type_guid=entry[:16].hex(),unique_guid=entry[16:32].hex(),name_utf16le=entry[56:128].hex())
        values.update({destination+'_'+key:value for key,value in fields.items()})
    quota=volumes['lv_a_virtual_bytes']
    if external and quota!=roles['pool_data']['bytes']:
        raise ValueError('shared-pool A logical capacity must equal full physical Pool')
    if quota<16*1024**2 or quota%4096 or quota>roles['pool_data']['bytes']:
        raise ValueError('explicit aligned A capacity must fit physical Pool; no inferred quota')
    values.update(chunk_sectors=volumes['chunk_sectors'],low_water_blocks=volumes['low_water_blocks'],id_a=1,sectors_a=quota//512)
    profile=''.join(f'{k}={v}\n' for k,v in values.items()).encode('ascii')
    verified=verifier.verify(profile)
    return dict(profile=profile,manifest=dict(schema=1,kind='normal-android-thin-a-profile',
        layout_sha256=layout_sha256,tool_sha256=tool_sha256,profile_sha256=sha(profile),
        lv_a_virtual_bytes=quota,chunk_sectors=volumes['chunk_sectors'],native_verification=verified,
        backup_policy='external-computer' if external else 'local-independent',
        lv_capacity_policy='shared-pool' if external else 'explicit-quota',
        future_b_virtual_bytes=quota if external else None,
        android_available_space_policy='physical-pool-free',
        android_available_space_runtime_verified=False,
        trusted_installation_required=True,deployable=False,startup_ready=False,
        configuration_path='/vendor/etc/multios/thin-a.profile',blocked_gates=list(BLOCKED_GATES)))


def build_candidate(compiled,vendor_fstab,ramdisk_fstab,target_rc,output,*,profile='os4-a',data_initialization='existing'):
    """Create inert inputs for a later image assembler, preserving original ROM.

    Desired image metadata is recorded explicitly; host umask/chown is not a
    substitute for actual EROFS/cpio ownership, labels or policy acceptance.
    """
    profile_name=profile
    mode=android._initialization(profile_name,data_initialization)
    slot='b' if profile_name=='pixelos-b' else 'a'
    id_selected=2 if slot=='b' else 1
    profile=compiled['profile'];manifest=compiled['manifest']
    if not isinstance(profile,bytes) or sha(profile)!=manifest['profile_sha256']:
        raise ValueError('compiled profile digest differs')
    vendor_path,vendor=android._read_source(vendor_fstab)
    ramdisk_path,ramdisk=android._read_source(ramdisk_fstab)
    target_path,target=android._read_source(target_rc)
    if os.path.samefile(vendor_path,ramdisk_path):raise ValueError('distinct original vendor and ramdisk fstab inputs required')
    fstabs=android.compile_fstabs(vendor,ramdisk,profile_name,data_initialization=mode)
    gate=init_gate.build_candidate(target,PIXEL_TARGET_RC_SHA256 if slot=='b' else TARGET_RC_SHA256)
    if slot=='b':
        # Reuse the exact upstream late-fs hook. Change only our inserted names.
        for key in ('target_rc','service_rc'):
            gate[key]=gate[key].replace(b'vendor.multios-thin-a',b'vendor.multios-thin-b').replace(
                b'vendor.multios-ready-a',b'vendor.multios-ready-b').replace(
                b'vendor.multios.a.ready',b'vendor.multios.b.ready').replace(
                b'/vendor/bin/multios-thin-activate-a',b'/vendor/bin/multios-thin-activate-b').replace(
                b'/vendor/bin/multios-thin-ready-a',b'/vendor/bin/multios-thin-ready-b')
    # Three real cold tool calls each have a 120-second fault deadline. The old
    # RAM lab's 30-second activation service cannot cover this product path.
    service=gate['service_rc'].replace(b'    timeout_period 30\n',b'    timeout_period 420\n',1)
    existing_service=service
    if mode=='first-install':
        service=service.replace(f'/vendor/bin/multios-thin-activate-{slot}\n'.encode(),
                                f'/vendor/bin/multios-thin-first-install-{slot}\n'.encode(),1)
    bodies={f'thin-{slot}.profile':profile,'vendor-fstab.qcom':fstabs['vendor'],
        f'thin-{slot}.fstab.sha256':sha(fstabs['vendor']).encode('ascii')+b'\n',
        'ramdisk-fstab.qcom':fstabs['ramdisk'],'init.target.rc.proposal':gate['target_rc'],
        'init.multios.services.rc.proposal':service}
    if mode=='first-install':
        ordinary=android.compile_fstabs(vendor,ramdisk,profile_name)
        bodies.update({'existing-vendor-fstab.qcom':ordinary['vendor'],
            'existing-ramdisk-fstab.qcom':ordinary['ramdisk'],
            'existing-init.multios.services.rc.proposal':existing_service,
            f'existing-thin-{slot}.fstab.sha256':sha(ordinary['vendor']).encode('ascii')+b'\n'})
    output=android._safe_path(output,missing_leaf=True)
    if output.exists():raise FileExistsError(output)
    if 'original_package' in (part.casefold() for part in output.parts):raise ValueError('original ROM output forbidden')
    result=dict(manifest,kind=f'normal-android-thin-{slot}-integration-inputs',automatic_init_installation=False,
        deployable=False,startup_ready=False,data_initialization=mode,
        source_hashes=dict(vendor_fstab=sha(vendor),ramdisk_fstab=sha(ramdisk),target_rc=sha(target)),
        artifact_hashes={name:dict(bytes=len(body),sha256=sha(body)) for name,body in bodies.items()},
        image_installation={f'thin-{slot}.profile':dict(path=f'/vendor/etc/multios/thin-{slot}.profile',uid=0,gid=0,mode='0444',
            selinux_label='u:object_r:vendor_multios_config_file:s0'),
            f'thin-{slot}.fstab.sha256':dict(path=f'/vendor/etc/multios/thin-{slot}.fstab.sha256',uid=0,gid=0,mode='0444',
                selinux_label='u:object_r:vendor_multios_config_file:s0')},
        activation_command=f'/vendor/bin/multios-thin-activate-{slot}',
        failure_reboot_target=gate['manifest']['failure_reboot_target'],
        tool_command='/vendor/bin/multios-pdata-tools',activation_timeout_seconds=420,
        ready_status='notifier and verifier built offline; production policy, hardware and failure-exit acceptance still block installation')
    if mode=='first-install':
        result['kind']=f'first-install-android-thin-{slot}-integration-inputs'
        result['blocked_gates']=list(result['blocked_gates'])+[
            f'first_install_empty_id{id_selected}_and_exclusive_installation','first_install_transition_before_next_boot']
        result['first_installation']=dict(formattable_mounts=['/data:f2fs'],
            format_via=f'original {"PixelOS" if slot=="b" else "OS4"} fs_mgr encryptFstab and vold encrypted block mapping',
            physical_metadata_format_allowed=False,**{f'empty_id{id_selected}_verified':False},
            switch_to_existing_before_next_boot=True,
            existing_artifacts=['existing-vendor-fstab.qcom','existing-ramdisk-fstab.qcom',
                f'existing-thin-{slot}.fstab.sha256','existing-init.multios.services.rc.proposal'])
        result['activation_command']=f'/vendor/bin/multios-thin-first-install-{slot}'
    with android._bound_output(output) as fd:
        android._check_output_identity(output,fd)
        for name,body in bodies.items():android._write_new(output,fd,name,body)
        for name,body in bodies.items():
            if android._read_output(output,fd,name)!=body:raise ValueError('startup candidate readback failed')
        for path,body in ((vendor_path,vendor),(ramdisk_path,ramdisk),(target_path,target)):
            if android._read_source(path)[1]!=body:raise ValueError('source changed during candidate generation')
        android._check_output_identity(output,fd)
        serialized=(json.dumps(result,ensure_ascii=False,indent=2)+'\n').encode()
        android._write_new(output,fd,'manifest.json',serialized)
        if android._read_output(output,fd,'manifest.json')!=serialized:raise ValueError('manifest readback differs')
        android._check_output_identity(output,fd)
        if fd is not None:os.fsync(fd)
    return result


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ('layout','layout-sha256','volumes','tool-sha256','compiler','vendor-fstab','ramdisk-fstab','target-rc','output'):
        parser.add_argument('--'+name,required=True)
    parser.add_argument('--data-initialization',choices=('existing','first-install'),default='existing',
        help='offline candidate mode; first-install requires separate empty-ID1 admission and transition')
    args=parser.parse_args();verifier=NativeProductionProfile(args.compiler)
    try:
        compiled=compile_profile(Path(args.layout).read_bytes(),args.layout_sha256,
            json.loads(Path(args.volumes).read_bytes(),object_pairs_hook=unique_object),args.tool_sha256,verifier)
        result=build_candidate(compiled,args.vendor_fstab,args.ramdisk_fstab,args.target_rc,args.output,
            data_initialization=args.data_initialization)
        print(json.dumps(result,ensure_ascii=False,indent=2));return 0
    finally:verifier.close()


if __name__=='__main__':raise SystemExit(main())
