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



def precheck_game_image(dump: Path, project: Path) -> None:
    """Read ID, fingerprint and file table BEFORE making any output directory."""
    sys.path.insert(0, str(project))
    from wiikit import disc
    from wiikit.disc import open_partition, safe_rel_path
    if not callable(getattr(disc.aes,'cbc_decrypt',None)) or not callable(getattr(disc.rvz,'Rvz',None)):
        fail('Private image reader dependencies incomplete. Apply the RC1 reader compatibility patch.')
    from game_input import parse_fst
    disk, volume = open_partition(str(dump))
    try:
        boot = volume.boot()
        if boot['raw'][:6] != GAME_ID.encode('ascii'):
            fail('Wrong game region/ID. Expected NTSC-U SLSEXJ.')
        if not (0 < boot['fst_size'] <= 64 * 1024 * 1024):
            fail('Game file-system table is unexpectedly large or empty.')
        off = boot['dol']
        length = volume.dol_size(off)
        if not (2 * 1024 * 1024 <= length <= 32 * 1024 * 1024):
            fail('Game executable has an unreasonable length.')
        dol = volume.read(off, length)
        if len(dol) != length or hashlib.sha256(dol).hexdigest() != DOL_SHA256:
            fail('Game main.dol fingerprint is not the tested NTSC-U version.')
        expected = parse_fst(volume.read(boot['fst'], boot['fst_size']))
        seen = set(); total = 0; count = 0
        for rel, _, size in volume.files():
            safe_rel_path(rel)  # rejects path traversal, Windows device names and ADS
            key = rel.replace('\\', '/').casefold()
            if key in seen:
                fail('Game archive contains conflicting case-insensitive file names.')
            seen.add(key)
            if not 0 <= size <= 1_500_000_000:
                fail('Disc file entry has an unreasonable size.')
            total += size; count += 1
            if count > 50_000 or total > 10 * 1024**3:
                fail('Game disc file table exceeds conservative safe limits.')
        if count != len(expected) or not 1000 <= count <= 50_000:
            fail('Unexpected number of files in the Wii game image.')
        print(f'Read-only disc precheck passed: {count} files, {total / 1e9:.2f} GB; verified original DOL.')
    finally:
        disk.close()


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



