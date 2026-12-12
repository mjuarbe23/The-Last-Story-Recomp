"""Preserved disc fingerprint, extraction precheck and build logging helpers."""
from __future__ import annotations
import hashlib, os, subprocess, sys, time
from pathlib import Path
GAME_ID = 'SLSEXJ'
DOL_SHA256 = '398fe2ca388ba4173b5e65dcc5c9fc7caadaa8b3a79ed7bce646b55e35099997'
def fail(s): raise RuntimeError(s)
def sha256(path):
    with Path(path).open('rb') as f:
        h=hashlib.sha256()
        for block in iter(lambda:f.read(1024*1024),b''): h.update(block)
        return h.hexdigest()

def normalize_staged_source_times(*roots: Path) -> None:
    """Repair source mtimes in the NEW build destination only.

    ZIP stores wall-clock timestamps without UTC offsets. An archive created
    in UTC can unpack on Eastern-time Windows with build inputs five hours
    in the future. CMake then regenerates build.ninja indefinitely because
    its inputs remain newer than the manifest. Never touch the user's dump,
    original project, outside files, or system clock.
    """
    cutoff = time.time() - 30.0
    corrected = 0
    for root in roots:
        for path in root.rglob('*'):
            if path.is_symlink():
                fail('Unexpected symbolic link in staged project: ' + str(path))
            if not path.is_file():
                continue
            st = path.stat()
            if st.st_mtime > cutoff:
                # Clamp newly staged sources to slightly before CMake configure.
                os.utime(path, (st.st_atime, cutoff))
                corrected += 1
    if corrected:
        print(f'Normalized {corrected} staged source timestamps for stable CMake/Ninja builds.')


def run(args: list[str], cwd: Path, log: Path, env: dict):
    with log.open('a', encoding='utf-8') as output:
        output.write('\n--- ' + subprocess.list2cmdline(list(map(str,args))) + '\n')
        output.flush()
        proc = subprocess.Popen([str(x) for x in args], cwd=str(cwd),
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                encoding='utf-8', errors='replace', text=True,
                                env=env, shell=False)
        assert proc.stdout is not None
        for line in proc.stdout:
            print(line, end='', flush=True)
            output.write(line)
        status = proc.wait()
    if status:
        fail(f'Build command exited with code {status}; see {log}')



def verify_dol(extract: Path):
    boot = extract / 'sys/boot.bin'
    dol = extract / 'sys/main.dol'
    if not boot.is_file() or not dol.is_file():
        fail('Disc extraction is incomplete: no boot.bin/main.dol.')
    with boot.open('rb') as handle:
        game_id = handle.read(6)
    if game_id != GAME_ID.encode('ascii'):
        fail('Wrong game or region. Requires an unmodified NTSC-U SLSEXJ dump.')
    if sha256(dol) != DOL_SHA256:
        fail('Game main.dol is not the tested NTSC-U version. Build halted.')
    print('Game ID and main.dol checksum verified.')
    return dol



