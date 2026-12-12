"""Enumerate physical playback-device names through the user's bundled SDL3 DLL.

No audio data or state is stored, and system-wide volume is never changed.
"""
from ctypes import CDLL, POINTER, byref, c_bool, c_char_p, c_int, c_uint32, c_void_p
from pathlib import Path

SDL_INIT_AUDIO = 0x00000010


def playback_device_names(sdl_dll_path: Path | None) -> list[str]:
    if sdl_dll_path is None or not sdl_dll_path.is_file():
        return []
    dll = CDLL(str(sdl_dll_path))
    dll.SDL_InitSubSystem.argtypes = [c_uint32]
    dll.SDL_InitSubSystem.restype = c_bool
    dll.SDL_QuitSubSystem.argtypes = [c_uint32]
    dll.SDL_QuitSubSystem.restype = None
    dll.SDL_GetAudioPlaybackDevices.argtypes = [POINTER(c_int)]
    dll.SDL_GetAudioPlaybackDevices.restype = POINTER(c_uint32)
    dll.SDL_GetAudioDeviceName.argtypes = [c_uint32]
    dll.SDL_GetAudioDeviceName.restype = c_char_p
    dll.SDL_free.argtypes = [c_void_p]
    dll.SDL_free.restype = None
    if not dll.SDL_InitSubSystem(SDL_INIT_AUDIO):
        return []
    try:
        count = c_int(0)
        ids = dll.SDL_GetAudioPlaybackDevices(byref(count))
        if not ids:
            return []
        try:
            names = []
            for index in range(min(count.value, 128)):
                raw = dll.SDL_GetAudioDeviceName(ids[index])
                if raw:
                    name = raw.decode('utf-8', 'replace').strip()
                    if name and name not in names:
                        names.append(name)
            return names
        finally:
            dll.SDL_free(ids)
    finally:
        dll.SDL_QuitSubSystem(SDL_INIT_AUDIO)
