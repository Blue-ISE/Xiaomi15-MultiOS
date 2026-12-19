# Xiaomi15-MultiOS
# Copyright 2026 Xiaomi15-MultiOS Contributors
#
# Original project:
# https://github.com/Blue-ISE/Xiaomi15-MultiOS
#
# SPDX-License-Identifier: Apache-2.0

"""Pure XML 2MiB->1MiB split for existing single-A ordinary mappings.

Upstream thin_dump/thin_check/thin_restore own binary metadata. Reuse the
project's strict XML contract, including extent bounds and feature rejection.
This function neither opens a file/device nor attests that its input is cold.
The caller must pin complete exports, tools, recorded geometry and data state.
"""
import hashlib
from xml.parsers import expat
from xml.sax.saxutils import quoteattr

from . import thin_metadata_contract as contract


def halve_dump(xml, *, pool_sectors, virtual_sectors, thin_id=1):
    """Return converted XML and arithmetic receipt, never write authority.

    Extents stay extents: runtime/memory scale with the bounded XML, without
    enumerating logical blocks. Halving chunk bytes while doubling all block
    indexes/lengths preserves mapped-sector addresses, holes and timestamps.
    """
    if (type(xml) is not bytes or not 0 < len(xml) <= contract.MAX_DUMP_BYTES
            or any(type(v) is not int or not 0 < v <= 2**45 or v % 4096
                   for v in (pool_sectors, virtual_sectors))
            or type(thin_id) is not int or thin_id != 1):
        raise ValueError('bounded bytes, aligned geometry and existing single A required')
    expected=dict(data_block_sectors=4096,virtual_sectors=virtual_sectors,
                  thin_id=thin_id,binding={'roles':{'data':{'sectors512':pool_sectors}}})
    state=contract._Dump(expected)
    parser=expat.ParserCreate('UTF-8')
    output=[]

    def start(name,attrs):
        state.start(name,attrs)
        a=dict(attrs)
        if name=='superblock':
            a['data_block_size']='2048'
            a['nr_data_blocks']=str(int(a['nr_data_blocks'])*2)
        elif name=='device':a['mapped_blocks']=str(int(a['mapped_blocks'])*2)
        else:
            single=name=='single_mapping'
            a=dict(origin_begin=str(int(a['origin_block' if single else 'origin_begin'])*2),
                   data_begin=str(int(a['data_block' if single else 'data_begin'])*2),
                   length=str(2 if single else int(a['length'])*2),time=a['time'])
        output.append('<'+('range_mapping' if name=='single_mapping' else name)+' '+
                      ' '.join(k+'='+quoteattr(v) for k,v in a.items())+'>')

    def end(name):
        state.end(name)
        output.append('</'+('range_mapping' if name=='single_mapping' else name)+'>\n')

    parser.StartElementHandler=start
    parser.EndElementHandler=end
    parser.CharacterDataHandler=state.text
    parser.StartDoctypeDeclHandler=state.forbidden
    parser.EntityDeclHandler=state.forbidden
    parser.ExternalEntityRefHandler=state.forbidden
    parser.ProcessingInstructionHandler=state.forbidden
    try:parser.Parse(xml,True)
    except expat.ExpatError as error:raise ValueError('malformed complete upstream XML') from error
    if not state.closed or state.stack or not state.mapped:
        raise ValueError('complete nonempty existing A required; seed creation forbidden')
    physical=sorted(state.physical)
    if any(left[1]>right[0] for left,right in zip(physical,physical[1:])):
        raise ValueError('physical aliases or snapshot sharing forbidden')
    body=''.join(output).encode('utf-8')
    if len(body)>2*contract.MAX_DUMP_BYTES:raise ValueError('converted XML bound exceeded')
    return body,dict(schema=1,source_sha256=hashlib.sha256(xml).hexdigest(),
        converted_sha256=hashlib.sha256(body).hexdigest(),source_chunk_sectors=4096,
        target_chunk_sectors=2048,pool_sectors=pool_sectors,virtual_sectors=virtual_sectors,
        thin_id=thin_id,mapped_bytes=state.mapped*4096*512,mapping_records=state.records,
        transaction=state.superblock['transaction'],device_write_allowed=False,
        cold_export_attested=False)
