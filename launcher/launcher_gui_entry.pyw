"""Console-free entry point for The Last Story's existing Python/tkinter UI.

The native Windows EXE launches this script with the already-installed pythonw.
Errors are written only inside this game's own logs folder and surfaced in a
Windows dialog, rather than disappearing because no console exists.
"""
from __future__ import annotations
import contextlib
import datetime
from pathlib import Path
import runpy
import sys
import traceback

root = Path(__file__).resolve().parent.parent
logs = root / 'logs'
try:
    logs.mkdir(parents=True, exist_ok=True)
    with (logs / 'launcher-startup.log').open('a', encoding='utf-8') as log:
        log.write('\n=== Launcher started ' + datetime.datetime.now().isoformat(timespec='seconds') + ' ===\n')
        with contextlib.redirect_stderr(log), contextlib.redirect_stdout(log):
            try:
                runpy.run_path(str(Path(__file__).resolve().with_name('TheLastStoryLauncher.py')),
                               run_name='__main__')
            except SystemExit as exc:
                if exc.code not in (0, None):
                    raise RuntimeError(f'Launcher exited with code {exc.code}') from exc
            except BaseException:
                traceback.print_exc(file=log)
                log.flush()
                raise
except BaseException:
    try:
        import ctypes
        ctypes.windll.user32.MessageBoxW(None,
            f'The Last Story launcher could not start.\n\nSee: {logs / "launcher-startup.log"}',
            'The Last Story Launcher', 0x10)
    except Exception:
        pass
    sys.exit(1)
