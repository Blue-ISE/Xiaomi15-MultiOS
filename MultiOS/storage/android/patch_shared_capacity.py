# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Offline, pinned services.jar patch; does not modify source images or devices."""
from __future__ import annotations
import argparse
import copy
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import zipfile

TARGETS = (
    ('Lcom/android/server/usage/StorageStatsService;', 'getFreeBytes',
     '(Ljava/lang/String;Ljava/lang/String;)J', 2),
    ('Lcom/android/server/StorageManagerService;', 'getAllocatableBytes',
     '(Ljava/lang/String;ILjava/lang/String;)J', 3),
)
HELPER_NAME = 'multiosCapInternalAvailable'


def sha256(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def patch_class(text, owner, name, proto, last_parameter):
    if f'.class public {owner}' not in text and not re.search(
            r'^\.class [^\n]* ' + re.escape(owner) + r'$', text, re.M):
        raise ValueError('unexpected class identity')
    if HELPER_NAME in text or 'multiosOriginal_' in text:
        raise ValueError('already patched or conflicting helper')
    declarations = list(re.finditer(r'^\.method ([^\n]+)\n(.*?)^\.end method\n?', text, re.M | re.S))
    selected = [m for m in declarations if m.group(1).split()[-1] == name + proto]
    if len(selected) != 1:
        raise ValueError('exactly one target method required')
    method = selected[0]
    flags = method.group(1)[:-len(name + proto)].split()
    if flags != ['public']:
        raise ValueError('expected public nonstatic instance method')
    returns = re.findall(r'^\s*return-wide [vp]\d+\s*$', method.group(2), re.M)
    if not returns:
        raise ValueError('concrete returning method required')
    renamed = method.group(0).replace('.method public ' + name + proto,
                                     '.method public multiosOriginal_' + name + proto, 1)
    wrapper = f'''.method public {name}{proto}
    .locals 2
    invoke-virtual/range {{p0 .. p{last_parameter}}}, {owner}->multiosOriginal_{name}{proto}
    move-result-wide v0
    invoke-static {{p1, v0, v1}}, {owner}->{HELPER_NAME}(Ljava/lang/String;J)J
    move-result-wide v0
    return-wide v0
.end method
'''
    helper = f'''
.method private static {HELPER_NAME}(Ljava/lang/String;J)J
    .locals 4
    if-nez p0, :multios_unchanged
    new-instance v0, Ljava/io/File;
    const-string v1, "/data"
    invoke-direct {{v0, v1}}, Ljava/io/File;-><init>(Ljava/lang/String;)V
    invoke-virtual {{v0}}, Ljava/io/File;->getUsableSpace()J
    move-result-wide v0
    const-wide/16 v2, 0x0
    invoke-static {{v0, v1, v2, v3}}, Ljava/lang/Math;->max(JJ)J
    move-result-wide v0
    invoke-static {{p1, p2, v0, v1}}, Ljava/lang/Math;->min(JJ)J
    move-result-wide p1
    :multios_unchanged
    return-wide p1
.end method
'''
    result = text[:method.start()] + renamed + '\n' + wrapper + text[method.end():] + helper
    return result, dict(owner=owner, name=name, prototype=proto,
                        original_return_count=len(returns),
                        original_method_sha256=hashlib.sha256(method.group(0).encode()).hexdigest(),
                        transformed_method_sha256=hashlib.sha256(renamed.encode()).hexdigest())


def method_map(text):
    return {m.group(1).split()[-1]: m.group(0) for m in re.finditer(
        r'^\.method ([^\n]+)\n.*?^\.end method\n?', text, re.M | re.S)}


def verify_target(original, patched, owner, name, proto):
    """Every pre-existing method including debug/catch/register text must survive."""
    before, after = method_map(original), method_map(patched)
    original_key = name + proto
    renamed_key = 'multiosOriginal_' + original_key
    expected_extra = {renamed_key, HELPER_NAME + '(Ljava/lang/String;J)J'}
    if set(after) != set(before) | expected_extra:
        raise ValueError('unexpected target method set')
    for key, body in before.items():
        actual = after[renamed_key] if key == original_key else after[key]
        if key == original_key:
            actual = actual.replace('.method public multiosOriginal_' + original_key,
                                    '.method public ' + original_key, 1)
        if actual != body:
            raise ValueError('pre-existing method changed: ' + owner + '->' + key)
    if class_metadata(original) != class_metadata(patched):
        raise ValueError('target class metadata or fields changed: ' + owner)


def class_metadata(text):
    text = re.sub(r'^\.method [^\n]+\n.*?^\.end method\n?', '', text, flags=re.M | re.S)
    defaults = {'Z': 'false', 'B': '0x0', 'S': '0x0', 'I': '0x0',
                'J': '0x0L', 'F': '0.0f', 'D': '0.0', 'C': "'\\u0000'"}

    def normalize(match):
        declaration, datatype, value = match.groups()
        expected = 'null' if datatype.startswith(('L', '[')) else defaults.get(datatype)
        return declaration + ':' + datatype if value == expected else match.group(0)

    text = re.sub(r'^(\.field (?=[^\n]*\bstatic\b)[^\n]*):([^ \n]+) = ([^\n]+)$',
                  normalize, text, flags=re.M)
    return '\n'.join(line for line in text.splitlines()
                     if line.strip() and not line.lstrip().startswith('#'))


def pack_jar(original, destination, replacements):
    with zipfile.ZipFile(destination, 'x') as candidate:
        candidate.comment = original.comment
        for info in original.infolist():
            body = replacements[info.filename] if info.filename in replacements else original.read(info.filename)
            # writestr mutates header_offset/CRC/size on its supplied ZipInfo.
            # Keep the original reader's metadata intact for independent checks.
            candidate.writestr(copy.copy(info), body)


def build(source, source_pin, tool, tool_pin, output, java='java', javac='javac'):
    source, tool, output = Path(source), Path(tool), Path(output)
    for file, pin in ((source, source_pin), (tool, tool_pin)):
        if not re.fullmatch('[0-9a-f]{64}', pin) or pin == '0'*64 or sha256(file) != pin:
            raise ValueError('independently pinned ordinary input required')
    if not source.is_file() or not tool.is_file() or source.is_symlink() or tool.is_symlink():
        raise ValueError('ordinary source/tool required')
    with zipfile.ZipFile(source) as jar:
        names = jar.namelist()
        if len(names) != len(set(names)):
            raise ValueError('duplicate JAR entries')
        for name in names:
            if re.fullmatch(r'classes\d*\.dex', name) and jar.read(name)[:8] != b'dex\n039\0':
                raise ValueError('this pinned adapter requires source DEX 039')
        if any(re.fullmatch(r'META-INF/[^/]+\.(SF|RSA|DSA|EC)', n, re.I) for n in names):
            raise ValueError('signed JAR requires independent signing plan')
        manifest = jar.read('META-INF/MANIFEST.MF') if 'META-INF/MANIFEST.MF' in names else b''
        if b'-Digest:' in manifest:
            raise ValueError('manifest contains authenticated entry digests')
    output.mkdir(parents=True, exist_ok=False)
    report = dict(kind='offline-framework-shared-capacity-candidate', deployable=False,
                  source=str(source), source_sha256=source_pin, tool=str(tool), tool_sha256=tool_pin,
                  phone_operations=0, system_images_modified=0, steps=[], methods=[])

    def run(args, label):
        result = subprocess.run([str(a) for a in args], capture_output=True, timeout=240)
        (output/(label+'.stdout')).write_bytes(result.stdout)
        (output/(label+'.stderr')).write_bytes(result.stderr)
        report['steps'].append(dict(name=label, argv=[str(a) for a in args], returncode=result.returncode))
        (output/'manifest.json').write_text(json.dumps(report, indent=2)+'\n')
        if result.returncode:
            raise ValueError('upstream tool failed: ' + label)
        return result.stdout.decode('utf-8')

    bridge = Path(__file__).with_name('SharedCapacitySmali.java')
    shutil.copyfile(bridge, output/bridge.name)
    run([javac, '-cp', tool, '-d', output, output/bridge.name], 'bridge-compile')
    classpath = str(output) + os.pathsep + str(tool)

    def invoke(label, *arguments):
        return run([java, '-Xmx2048m', '-cp', classpath, 'SharedCapacitySmali', *arguments], label)

    entries = invoke('inspect-original', 'inspect', source, output/'original-smali')
    owners = {}
    for entry, owner in re.findall(r'^ENTRY (\S+) (\S+)[\r]*$', entries, re.M):
        if owner in owners:
            raise ValueError('duplicate target class')
        owners[owner] = entry
    if set(owners) != {t[0] for t in TARGETS}:
        raise ValueError('both existing target classes required')
    for owner, name, proto, end in TARGETS:
        relative = owner[1:-1] + '.smali'
        path = output/'original-smali'/owners[owner]/relative
        text = path.read_text(encoding='utf-8')
        changed, method_report = patch_class(text, owner, name, proto, end)
        destination = output/'patched-smali'/owners[owner]/relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_text(changed, encoding='utf-8')
        method_report['dex_entry'] = owners[owner]
        method_report['original_class_sha256'] = sha256(path)
        method_report['patched_class_sha256'] = sha256(destination)
        report['methods'].append(method_report)
    changed_entries = set(owners.values())
    with zipfile.ZipFile(source) as original:
        for index, entry in enumerate(sorted(changed_entries)):
            old = output/('original-'+entry)
            old.write_bytes(original.read(entry))
            new = output/('candidate-'+entry)
            invoke('merge-'+str(index), 'merge', source, entry, output/'patched-smali'/entry, new)
            verification = invoke('verify-'+str(index), 'verify', old, new,
                                  output/'verified-smali'/entry)
            report.setdefault('unchanged_class_checks', []).append(verification.strip())
        for owner, name, proto, _ in TARGETS:
            relative = owner[1:-1] + '.smali'
            verify_target((output/'original-smali'/owners[owner]/relative).read_text(encoding='utf-8'),
                          (output/'verified-smali'/owners[owner]/relative).read_text(encoding='utf-8'),
                          owner, name, proto)
        destination = output/'services.jar'
        pack_jar(original, destination, {
            entry: (output/('candidate-'+entry)).read_bytes() for entry in changed_entries})
        with zipfile.ZipFile(destination) as candidate:
            if original.namelist() != candidate.namelist():
                raise ValueError('JAR entry set/order changed')
            for entry in original.namelist():
                if entry not in changed_entries and original.read(entry) != candidate.read(entry):
                    raise ValueError('unrelated JAR entry changed')
    if sha256(source) != source_pin or sha256(tool) != tool_pin:
        raise ValueError('input changed during transformation')
    report.update(candidate_sha256=sha256(destination), changed_dex_entries=sorted(changed_entries),
                  verification='upstream smali assemble; every untargeted class canonical text equal '
                               'after exact typed-static-default normalization; '
                               'every existing targeted method canonical text equal after declared rename; '
                               'all unaffected JAR entries byte equal')
    (output/'manifest.json').write_text(json.dumps(report, indent=2)+'\n')
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', required=True)
    parser.add_argument('--source-sha256', required=True)
    parser.add_argument('--tool', required=True)
    parser.add_argument('--tool-sha256', required=True)
    parser.add_argument('--output', required=True)
    args = parser.parse_args()
    report = build(args.source, args.source_sha256, args.tool, args.tool_sha256, args.output)
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
