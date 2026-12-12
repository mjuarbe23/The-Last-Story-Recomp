"""Compile a console-free Windows launcher on the current Windows x64 machine.

Uses bundled, locally copied LLVM/MinGW compiler. Embeds the user-approved
TLS icon using the native Win32 resource API; no windres, pip, network,
registry, admin, Python packages, or Windows policy changes are needed.
"""
from __future__ import annotations
import argparse
import ctypes
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

BASE = Path(__file__).resolve().parent
SOURCE = BASE / 'TheLastStoryLauncher.c'
LAUNCHER = 'The Last Story Launcher.exe'


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def win_icon_resource(executable: Path, icon_file: Path) -> None:
    require(sys.platform == 'win32', 'Icon embedding requires Windows.')
    ico = icon_file.read_bytes()
    require(len(ico) >= 22, 'Icon is too short.')
    reserved, typ, count = struct.unpack_from('<HHH', ico)
    require(reserved == 0 and typ == 1 and 1 <= count <= 32, 'Not a valid .ico header.')
    require(6 + 16 * count <= len(ico), 'Icon directory truncated.')
    group = bytearray(struct.pack('<HHH', 0, 1, count))
    images = []
    for i in range(count):
        w, h, colors, unused, planes, bpp, length, offset = struct.unpack_from('<BBBBHHII', ico, 6+16*i)
        require(length and offset + length <= len(ico), 'Invalid image bounds in game icon.')
        images.append((i+1, ico[offset:offset+length]))
        group.extend(struct.pack('<BBBBHHIH', w,h,colors,unused,planes,bpp,length,i+1))

    api = ctypes.WinDLL('kernel32', use_last_error=True)
    api.BeginUpdateResourceW.argtypes = [ctypes.c_wchar_p, ctypes.c_int]
    api.BeginUpdateResourceW.restype = ctypes.c_void_p
    api.UpdateResourceW.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
                                    ctypes.c_ushort, ctypes.c_void_p, ctypes.c_uint]
    api.UpdateResourceW.restype = ctypes.c_int
    api.EndUpdateResourceW.argtypes = [ctypes.c_void_p, ctypes.c_int]
    api.EndUpdateResourceW.restype = ctypes.c_int
    h = api.BeginUpdateResourceW(str(executable), False)
    require(bool(h), f'Cannot open launcher for icon update (Win32 {ctypes.get_last_error()}).')
    commit = False
    try:
        for number, data in images:
            buf = ctypes.create_string_buffer(data)
            ok = api.UpdateResourceW(h, ctypes.c_void_p(3), ctypes.c_void_p(number),
                                     0, buf, len(data))
            require(ok, f'Could not embed icon image #{number} (Win32 {ctypes.get_last_error()}).')
        group_buf = ctypes.create_string_buffer(bytes(group))
        ok = api.UpdateResourceW(h, ctypes.c_void_p(14), ctypes.c_void_p(1),
                                 0, group_buf, len(group))
        require(ok, f'Could not embed game icon group (Win32 {ctypes.get_last_error()}).')
        commit = True
    finally:
        result = api.EndUpdateResourceW(h, not commit)
        require(result, f'Could not finish icon update (Win32 {ctypes.get_last_error()}).')


def verify_windows_gui_pe(executable: Path) -> None:
    # Inspect header only: require x64 PE32+ with GUI rather than console subsystem.
    with executable.open('rb') as f:
        head = f.read(4096)
    require(len(head) >= 256 and head[:2] == b'MZ', 'Launcher is not a PE executable.')
    pe_off = struct.unpack_from('<I', head, 0x3c)[0]
    require(pe_off + 24 + 70 <= len(head) and head[pe_off:pe_off + 4] == b'PE\0\0',
            'Invalid native Windows executable header.')
    machine = struct.unpack_from('<H', head, pe_off + 4)[0]
    opt_size = struct.unpack_from('<H', head, pe_off + 20)[0]
    opt_off = pe_off + 24
    require(machine == 0x8664 and opt_size >= 70 and
            struct.unpack_from('<H', head, opt_off)[0] == 0x20b,
            'Launcher compiler produced something other than Windows x64 PE32+.')
    subsystem = struct.unpack_from('<H', head, opt_off + 68)[0]
    require(subsystem == 2, 'The launcher was not compiled as a console-free Windows GUI executable.')


def build(install: Path, python_exe: Path, compiler: Path, *, overwrite: bool = False, env: dict | None = None) -> Path:
    require(sys.platform == 'win32', 'This launcher must be built on Windows.')
    install = install.resolve(strict=True)
    source_script = install / 'TheLastStoryLauncher' / 'launcher_gui_entry.pyw'
    icon_file = install / 'TheLastStoryLauncher' / 'assets' / 'tls.ico'
    game_binary = install / 'pc-thelaststory' / 'build' / 'recomp-build' / 'wiiboot.exe'
    require(source_script.is_file() and icon_file.is_file() and game_binary.is_file(),
            'This folder is not a completed The Last Story build (game/UI/icon missing).')
    pythonw = install / 'runtime/python/pythonw.exe'
    require(pythonw.is_file(), 'Python was installed without pythonw.exe; a console-free UI cannot start.')
    require(compiler.is_file(), 'Missing local compiler: ' + str(compiler))
    require(SOURCE.is_file(), 'Native launcher source file missing.')
    dst_exe = install / LAUNCHER
    require(not dst_exe.exists() or overwrite, 'Refusing to replace an existing launcher EXE.')
    # Stage compiler output in this same install directory; only replace after it is complete.
    with tempfile.TemporaryDirectory(prefix='_tls_launcher_', dir=str(install)) as stage:
        exe = Path(stage) / LAUNCHER
        cmd = [str(compiler), '-O2', '-municode', '-mwindows',
               '-DUNICODE', '-D_UNICODE', str(SOURCE), '-o', str(exe),
               '-lole32', '-lshell32', '-luuid']
        result = subprocess.run(cmd, capture_output=True, text=True, timeout=90, shell=False, env=env)
        require(result.returncode == 0,
                f'Native launcher compiler failed:\n{result.stderr[-4000:]}')
        require(exe.is_file() and exe.stat().st_size > 10_000, 'Native launcher executable missing or too small.')
        win_icon_resource(exe, icon_file)
        verify_windows_gui_pe(exe)
        # Both outputs stay within the existing user-selected installation.
        exe.replace(dst_exe)
    return dst_exe


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--install', type=Path, required=True)
    parser.add_argument('--compiler', type=Path, default=None)
    parser.add_argument('--overwrite', action='store_true', help='Explicitly replace old launcher outputs (not game files)')
    shortcut = parser.add_mutually_exclusive_group()
    shortcut.add_argument('--desktop-shortcut', action='store_true', help='Opt in to creating a desktop shortcut')
    shortcut.add_argument('--ask-shortcut', action='store_true', help='Ask whether to create a Desktop shortcut')
    args = parser.parse_args()
    search_roots = [Path(f'{drive}:/msys64/clang64/bin/clang.exe') for drive in 'CDE']
    search_roots += [Path(shutil.which('clang') or '.')]
    compiler = args.compiler or next((c for c in search_roots if c.is_file()), None)
    require(compiler is not None and compiler.is_file(),
            'clang.exe not found; use --compiler to specify an existing local clang.exe.')
    executable = build(args.install, Path(sys.executable), compiler, overwrite=args.overwrite)
    print('Native GUI launcher created:', executable)
    want_shortcut = args.desktop_shortcut
    if args.ask_shortcut:
        try:
            import tkinter as tk
            from tkinter import messagebox
            top = tk.Tk(); top.withdraw()
            try:
                want_shortcut = messagebox.askyesno('The Last Story',
                    'Create a Desktop shortcut to The Last Story Launcher.exe?\n\n'
                    'Only your Desktop will be changed if you select Yes.', parent=top)
            finally:
                top.destroy()
        except (OSError, tk.TclError) as exc:
            print('Shortcut prompt unavailable; skipping:', exc)
    if want_shortcut:
        p = subprocess.run([str(executable), '--make-desktop-shortcut'], shell=False, timeout=45)
        if p.returncode:
            print('Desktop shortcut not created. The launcher itself is ready.', file=sys.stderr)
    else:
        print('Desktop shortcut not created (opt-in required).')

if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, OSError, ValueError, subprocess.TimeoutExpired) as exc:
        print('STOP:', exc, file=sys.stderr)
        sys.exit(1)
