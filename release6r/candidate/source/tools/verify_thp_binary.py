#!/usr/bin/env python3
"""Read-only PE/COFF proof of the original The Last Story THP hook call order.

Checks the actual native `wiiboot.exe` machine code.  Identifies the known
C++ symbols using the COFF symbol table, then checks that the three direct
CALL targets in f_805B6478 are in this order:
    f_805B53D0 (draw THP), gx_mark_thp_frame, f_805B4DF4 (post-draw).
The marker must immediately follow the draw call. No shell, network, game
execution, or filesystem mutation is involved.
"""
from __future__ import annotations
import argparse
import json
from pathlib import Path
import struct

SYMBOLS = {
    'thp': b'_Z10f_805B6478R10PPCContext',
    'draw': b'_Z10f_805B53D0R10PPCContext',
    'marker': b'_Z17gx_mark_thp_framev',
    'after': b'_Z10f_805B4DF4R10PPCContext',
}

class THPProofError(ValueError):
    pass


def verify_pe_thp_hook(exe: Path) -> dict:
    path = Path(exe)
    raw = path.read_bytes()
    if len(raw) < 4096 or raw[:2] != b'MZ':
        raise THPProofError('Not a complete Windows PE executable')
    pe = struct.unpack_from('<I', raw, 0x3C)[0]
    if pe < 64 or pe + 24 > len(raw) or raw[pe:pe+4] != b'PE\0\0':
        raise THPProofError('Windows PE/COFF header missing')
    coff = pe + 4
    machine, sections, timestamp, symptr, nsyms, optsize, characteristics = struct.unpack_from('<HHIIIHH', raw, coff)
    if machine != 0x8664 or not 1 <= sections <= 96:
        raise THPProofError('Expected x86-64 PE with plausible sections')
    if not 0 < nsyms <= 1000000 or symptr < 64 or symptr + nsyms * 18 + 4 > len(raw):
        raise THPProofError('COFF symbol table unavailable; cannot independently certify hook')
    str_base = symptr + nsyms * 18
    str_len = struct.unpack_from('<I', raw, str_base)[0]
    if str_len < 4 or str_base + str_len > len(raw):
        raise THPProofError('Malformed COFF string table')
    section_map = {}
    sec_base = coff + 20 + optsize
    if sec_base + sections * 40 > len(raw):
        raise THPProofError('Truncated section table')
    for i in range(sections):
        offset = sec_base + i * 40
        name = raw[offset:offset+8].split(b'\x00', 1)[0]
        virtual_size, virtual_address, raw_size, raw_ptr = struct.unpack_from('<IIII', raw, offset+8)
        if raw_ptr + raw_size > len(raw):
            raise THPProofError('Invalid section bounds')
        section_map[i+1] = (name, virtual_address, raw_ptr, raw_size)
    found = {}
    all_funcs = []
    i = 0
    while i < nsyms:
        pos = symptr + i*18
        name_data = raw[pos:pos+8]
        if name_data[:4] == b'\0\0\0\0':
            noffset = struct.unpack_from('<I', name_data, 4)[0]
            if noffset < 4 or noffset >= str_len:
                raise THPProofError('Invalid COFF symbol name offset')
            start = str_base + noffset
            end = raw.find(b'\0', start, str_base+str_len)
            if end < 0:
                raise THPProofError('Unterminated COFF symbol name')
            name = raw[start:end]
        else:
            name = name_data.split(b'\0',1)[0]
        value, section_number, symtype, storage_class, aux_count = struct.unpack_from('<IhHBB', raw, pos+8)
        if storage_class == 2 and symtype == 0x20 and section_number in section_map:
            all_funcs.append((section_number, value, name))
        for key, symbol in SYMBOLS.items():
            if name == symbol:
                if key in found:
                    raise THPProofError('Duplicate expected symbol: ' + key)
                found[key] = (section_number, value)
        i += 1 + aux_count
    missing = list(set(SYMBOLS) - set(found))
    if missing:
        raise THPProofError('Missing C++ symbol(s): ' + ', '.join(sorted(missing)))
    if any(section_map[found[x][0]][0] != b'.text' for x in SYMBOLS):
        raise THPProofError('Expected function(s) not in .text')
    thp_section, thp_value = found['thp']
    _, rva, offset, raw_size = section_map[thp_section]
    next_functions = [value for sec, value, name in all_funcs if sec == thp_section and value > thp_value]
    end_value = min(next_functions) if next_functions else thp_value+8192
    size = min(8192, end_value-thp_value)
    if size < 50 or thp_value+size > raw_size:
        raise THPProofError('THP function has invalid boundaries')
    data = raw[offset+thp_value:offset+thp_value+size]
    calls = {key: [] for key in ('draw','marker','after')}
    # x86-64 direct CALL: E8 + signed displacement to next RIP.
    for i in range(len(data)-4):
        if data[i] != 0xE8:
            continue
        target = thp_value + i + 5 + struct.unpack_from('<i', data, i+1)[0]
        for key in calls:
            if found[key] == (thp_section, target):
                calls[key].append(i)
    if not all(len(calls[k]) == 1 for k in calls):
        raise THPProofError('Expected one direct call each for THP draw, guard marker, post-draw; found ' + str(calls))
    draw, marker, after = [calls[k][0] for k in ('draw','marker','after')]
    if not (draw + 5 == marker and marker + 5 <= after):
        raise THPProofError(f'THP marker is NOT immediately after video draw: draw +{draw:#x}, marker +{marker:#x}, post +{after:#x}')
    return {
        'status': 'PASS', 'executable': str(path),
        'function': 'f_805B6478',
        'draw_offset': f'0x{draw:x}',
        'marker_offset': f'0x{marker:x}',
        'postdraw_offset': f'0x{after:x}',
        'proof': 'native x86-64 direct-call target order: draw THP -> mark THP -> post-draw',
    }


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--exe', type=Path, required=True)
    p.add_argument('--json', action='store_true')
    args = p.parse_args()
    try:
        result = verify_pe_thp_hook(args.exe)
    except (OSError, ValueError, struct.error) as exc:
        raise SystemExit('STOP: Compiled THP hook verification failed: ' + str(exc))
    print(json.dumps(result,indent=2) if args.json else 'PASS: '+result['proof']+
          ' ('+result['draw_offset']+', '+result['marker_offset']+', '+result['postdraw_offset']+')')

if __name__ == '__main__':
    main()
