#!/usr/bin/env python3
"""Read-only generated-code parity gate against the user's working native recomp.

SHA-256 for all generated files, with ONLY machine-specific WIIKIT_RUNTIME
and nonfunctional recompilation elapsed time normalized. The marker and all
C++ sources must be byte-identical to the known-good uploaded source.
No installation, filesystem mutation, network or game execution.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys

BASELINE = Path(__file__).with_name('master-generated-hashes.json')
RUNTIME = re.compile(rb'(?m)^set\(WIIKIT_RUNTIME "([^"\r\n]+)"\)\r?$')
ELAPSED = re.compile(rb'(?m)^time[ \t]+(?:\d+)(?:\.\d+)? s\r?$')


def sha(b: bytes) -> str:
    return hashlib.sha256(b).hexdigest()


def normalized(name: str, raw: bytes, project: Path | None) -> bytes:
    if name == 'CMakeLists.txt':
        matches = list(RUNTIME.finditer(raw))
        if len(matches) != 1:
            raise ValueError('CMakeLists.txt must have exactly one WIIKIT_RUNTIME setting')
        runtime = matches[0].group(1).decode('utf-8', 'strict').replace('\\', '/')
        if project is not None:
            expected = str((project / 'wiikit/runtime').resolve()).replace('\\', '/')
            if runtime.casefold().rstrip('/') != expected.casefold().rstrip('/'):
                raise ValueError('Generated WIIKIT_RUNTIME does not point to this staged project: '
                                 + runtime + ' (expected ' + expected + ')')
        raw = RUNTIME.sub(b'set(WIIKIT_RUNTIME "<staged-project-runtime>")', raw)
    elif name == 'report.txt':
        if len(ELAPSED.findall(raw)) != 1:
            raise ValueError('report.txt must contain exactly one generated elapsed-time field')
        raw = ELAPSED.sub(b'time <elapsed> s', raw)
    return raw


def verify(root: Path, project: Path | None, baseline: dict) -> list[str]:
    if baseline.get('schema') != 'TLS-MASTER-RECOMP-PARITY-1':
        raise ValueError('Unexpected master parity schema')
    expected: dict = baseline['files']
    actual_files = {p.relative_to(root).as_posix() for p in root.rglob('*') if p.is_file()}
    problems = []
    for rel in sorted(set(expected) - actual_files):
        problems.append('MISSING: ' + rel)
    for rel in sorted(actual_files - set(expected)):
        problems.append('UNEXPECTED: ' + rel)
    for name in sorted(set(expected) & actual_files):
        p = root / name
        if p.is_symlink():
            problems.append('SYMLINK: ' + name)
            continue
        try:
            content = normalized(name, p.read_bytes(), project)
            got = sha(content)
        except (OSError, UnicodeError, ValueError) as exc:
            problems.append('INVALID: ' + name + ': ' + str(exc))
            continue
        if got != expected[name]:
            problems.append(f'CHANGED: {name} | generated={got} | master={expected[name]}')
    return problems


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--recomp', type=Path, required=True, help='Generated recomp source folder')
    p.add_argument('--project', type=Path, required=True, help='Staged pc-thelaststory source root')
    args = p.parse_args()
    baseline = json.loads(BASELINE.read_text(encoding='utf-8'))
    root = args.recomp.resolve(strict=True)
    project = args.project.resolve(strict=True)
    problems = verify(root, project, baseline)
    if problems:
        print('STOP: generated game source differs from the working development master. '
              'Compilation intentionally blocked. Differences: ' + str(len(problems)), flush=True)
        for line in problems[:30]:
            print('  ' + line, flush=True)
        if len(problems) > 30:
            print(f'  ... plus {len(problems)-30} more mismatches.', flush=True)
        return 1
    print(f'PASS: all {len(baseline["files"])} generated files match the working development master '
          '(only local CMake runtime path and generator elapsed time normalized).', flush=True)
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError) as err:
        raise SystemExit('STOP: master generated-code parity check failed: ' + str(err))
