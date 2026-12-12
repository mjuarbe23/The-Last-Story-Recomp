#!/usr/bin/env python3
"""Source-level THP ShadowGuard integration with verified original call order.

The original known-good Windows executable (November 30 backup) was
independently disassembled: inside f_805B6478, gx_mark_thp_frame runs
IMMEDIATELY AFTER f_805B53D0, BEFORE f_805B4DF4. v7.4 incorrectly
injected the marker at entry. This master-locked version verifies the exact generated
function fingerprint and replaces only an unpatched or recognized v7.4
injection. Unrecognized edits stop without modifying files.
"""
from __future__ import annotations
import argparse
import hashlib
from pathlib import Path

FUNC_HEADER = '// fn_805B6478\nvoid f_805B6478(PPCContext& c) {\n'
NEXT_HEADER = '// fn_805B6508\n'
FUNC_SHA256 = '69a73714846e134ef5c8a971249e458f0990d123adc3e6fb96bd6e25e842ba30'
DECL = '// TLS_THP_SHADOW_GUARD_V1: signal drawn THP frame to GX renderer.\nvoid gx_mark_thp_frame();\n'
CALL = '    gx_mark_thp_frame(); // TLS_THP_SHADOW_GUARD_V1 (after YUV draw)\n'
DRAW = '    c.lr = 0x805B64E4u; f_805B53D0(c);  // 805B64E0 bl 0x805b53d0\n'
POST = '    c.lr = 0x805B64E8u; f_805B4DF4(c);  // 805B64E4 bl 0x805b4df4\n'
INCLUDE = '#include "funcs.h"\n'


def fail(msg: str):
    raise RuntimeError(msg)


def apply(recomp_dir: Path, project_dir: Path, *, write=True) -> str:
    recomp_dir = Path(recomp_dir).resolve(strict=True)
    project_dir = Path(project_dir).resolve(strict=True)
    requirements = [
        ('wiikit/runtime/gx.cpp', 'void gx_mark_thp_frame()'),
        ('wiikit/runtime/video.h', 'VC_THP_FRAME'),
        ('wiikit/runtime/video.cpp', 'case VC_THP_FRAME:'),
        ('wiikit/runtime/tls_selfshadow_v1.inl', 'void mark_thp_frame()'),
    ]
    for rel, marker in requirements:
        src = project_dir / rel
        if not src.is_file() or src.is_symlink() or marker not in src.read_text(encoding='utf-8'):
            fail('THP runtime dependency missing: ' + rel + ' / ' + marker)
    found = []
    for path in recomp_dir.glob('recomp_*.cpp'):
        if path.is_symlink() or not path.is_file():
            fail('Unsafe generated source path: ' + str(path))
        raw = path.read_bytes()
        if b'void f_805B6478(PPCContext& c)' in raw:
            found.append((path, raw))
    if len(found) != 1:
        fail('Exactly one generated THP entry f_805B6478 required, found ' + str(len(found)))
    path, raw = found[0]
    if b'\0' in raw:
        fail('Unexpected binary data in generated source')
    newline = '\r\n' if b'\r\n' in raw else '\n'
    try:
        src = raw.decode('utf8').replace('\r\n', '\n')
    except UnicodeDecodeError:
        fail('Generated source is not UTF-8')
    if not src.startswith(INCLUDE) or src.count(FUNC_HEADER) != 1 or src.count(NEXT_HEADER) != 1:
        fail('Unknown generated THP source structure')
    start = src.index(FUNC_HEADER)
    end = src.index(NEXT_HEADER, start+len(FUNC_HEADER))
    func = src[start:end]
    call_count = func.count(CALL)
    if call_count > 1 or src.count(DECL) > 1:
        fail('Duplicated THP patch; refusing to stack edits')
    if call_count and src.count(DECL) != 1:
        fail('Partial THP patch: call present without exact declaration')
    if not call_count and (DECL in src or 'gx_mark_thp_frame(' in func):
        fail('Unknown existing THP hook; refusing edits')
    original = func.replace(CALL, '', 1) if call_count else func
    if hashlib.sha256(original.encode('utf8')).hexdigest() != FUNC_SHA256:
        fail('Generated THP function differs from audited NTSC-U baseline; nothing modified')
    if original.count(DRAW) != 1 or original.count(POST) != 1 or original.index(DRAW) > original.index(POST):
        fail('THP video draw/post-draw anchors changed; nothing modified')
    corrected = original.replace(DRAW, DRAW+CALL, 1)
    if corrected.index(DRAW) >= corrected.index(CALL) or corrected.index(CALL) >= corrected.index(POST):
        fail('THP hook call order incorrect; nothing modified')
    if corrected.count(CALL) != 1:
        fail('THP verification failed; nothing modified')
    done = (func == corrected and src.count(DECL) == 1)
    updated_src = src[:start] + corrected + src[end:]
    if not done and DECL not in updated_src:
        updated_src = updated_src.replace(INCLUDE, INCLUDE+DECL, 1)
    newbytes = updated_src.replace('\n', newline).encode('utf8')
    if hashlib.sha256(newbytes).hexdigest() != 'a44770a4ce4a39cc15f3029d480ea6ccd0102c2493736b8537fad3596993c50a':
        fail('THP patched file differs from the uploaded working master; nothing modified')
    if write and newbytes != raw:
        path.write_bytes(newbytes)
    if done:
        state = 'already present at verified post-video-draw position'
    elif call_count:
        state = 'corrected prior entry-position marker to post-video-draw position'
    else:
        state = 'inserted marker after actual THP video draw'
    return f'THP ShadowGuard {"PASS" if done or write else "READY"}: {state} in {path.name}'


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--recomp', type=Path, required=True)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--check-only', action='store_true')
    a = parser.parse_args()
    print(apply(a.recomp, a.project, write=not a.check_only), flush=True)

if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, OSError, ValueError) as exc:
        raise SystemExit('STOP: ' + str(exc))
