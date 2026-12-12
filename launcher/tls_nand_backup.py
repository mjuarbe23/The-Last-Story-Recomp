"""Verified, fail-closed pre-launch NAND backups for The Last Story GUI.

An unsaved game is allowed to launch; never manufacture a guest save. If
previous backups show that a save existed, a missing live save is an error.
Does not restore, clean up, or modify the live NAND.
"""
from __future__ import annotations

import datetime as dt
import hashlib
from pathlib import Path
import shutil
import stat
import uuid

SAVE_REL = Path('title/00010000/534c5345/data/savedata.dat')


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open('rb') as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b''):
            h.update(chunk)
    return h.hexdigest()


def save_present(path: Path) -> bool:
    try:
        mode = path.lstat().st_mode
    except FileNotFoundError:
        return False
    if not stat.S_ISREG(mode):
        raise OSError(f'Unsafe save path (not a regular file): {path}')
    return True


def prior_save_exists(backups_dir: Path) -> bool:
    # The GUI passes a different backup directory for each active NAND/API.
    # Recognize both old and new completed backup records.
    for record in backups_dir.iterdir():
        if not record.name.startswith('nand-') or not record.is_dir():
            continue
        if save_present(record / SAVE_REL):
            return True
        try:
            info = (record / 'BACKUP_INFO.txt').read_text(encoding='utf-8')
        except FileNotFoundError:
            continue
        if any(line.startswith('savedata.dat SHA256: ') for line in info.splitlines()):
            return True
    return False


def backup(nand_dir: Path, backups_dir: Path) -> Path:
    nand_dir = Path(nand_dir).resolve()
    backups_dir = Path(backups_dir).resolve()
    save = nand_dir / SAVE_REL
    if backups_dir == nand_dir or nand_dir in backups_dir.parents or backups_dir in nand_dir.parents:
        raise ValueError('Backup directory must not overlap the active NAND')
    if not nand_dir.is_dir():
        raise OSError(f'Active NAND directory missing: {nand_dir}')
    has_save = save_present(save)
    backups_dir.mkdir(parents=True, exist_ok=True)
    if not has_save and prior_save_exists(backups_dir):
        raise OSError(f'Cannot launch safely: a previous backup contains a save but the live save is missing: {save}. Existing backups were preserved.')
    stamp = dt.datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    target = backups_dir / f'nand-{stamp}'
    temp = backups_dir / f'.incomplete-{stamp}-{uuid.uuid4().hex[:8]}'
    try:
        shutil.copytree(nand_dir, temp)
        backup_save = temp / SAVE_REL
        if save_present(backup_save) != has_save or save_present(save) != has_save:
            raise OSError('NAND save presence changed during backup; game not launched')
        if has_save:
            original_hash = sha256(save)
            copied_hash = sha256(backup_save)
            if original_hash != copied_hash:
                raise OSError('NAND backup verification failed: savedata.dat SHA-256 mismatch')
            save_status = f'savedata.dat SHA256: {copied_hash}\n'
        else:
            save_status = 'savedata.dat: not created yet (no previous saved backup)\n'
        (temp / 'BACKUP_INFO.txt').write_text(
            f'Created: {dt.datetime.now().isoformat()}\n'
            f'Source: {nand_dir}\n'
            + save_status, encoding='utf-8')
        temp.rename(target)
        return target
    except Exception:
        if temp.exists():
            shutil.rmtree(temp, ignore_errors=True)
        raise
