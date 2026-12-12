"""The Last Story NTSC-U — a GUI front end for an existing wiikit/wiiboot build.

Requires Python 3.9+ with tkinter. No external Python packages.
Keeps game assets, saves, and builds untouched. Launches the existing executable.
"""
from __future__ import annotations

import datetime as dt
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tkinter as tk
from tkinter import messagebox, ttk

APP_VERSION = "0.9.0"
LAUNCHER_DIR = Path(__file__).resolve().parent
# Keep this launcher next to the pc-thelaststory folder in any install root.
ROOT = LAUNCHER_DIR.parent
PROJECT = ROOT / "pc-thelaststory"
EXE = PROJECT / "build" / "recomp-build" / "wiiboot.exe"
EXTRACT = PROJECT / "build" / "extract"
SYMBOLS = PROJECT / "build" / "recomp" / "symbols.tsv"
NAND = PROJECT / "build" / "nand"
FONTS = PROJECT / "build" / "fonts"
SHADER_LIST = PROJECT / "tools" / "shaderlist.txt"
KEYS = PROJECT / "build" / "keys.txt"
RUN_DIR = PROJECT / "build" / "run1"
LOGS = ROOT / "logs"
TEMP = ROOT / "tmp"
CONFIG = LAUNCHER_DIR / "settings.json"
BACKUPS = LAUNCHER_DIR / "backups"
ENHANCEMENT_MARKER = ROOT / "builds" / "graphics-phase1" / "wiiboot.sha256"
FXAA_MARKER = ROOT / "builds" / "fxaa-phase2" / "wiiboot.sha256"
FXAA_HAS_FILTERS = ROOT / "builds" / "fxaa-phase2" / "texture-filter.enabled"
SMAA_MARKER = ROOT / "builds" / "smaa-phase3" / "wiiboot.sha256"
SMAA_HAS_FILTERS = ROOT / "builds" / "smaa-phase3" / "texture-filter.enabled"
CONTROLS_MARKER = ROOT / "builds" / "controls-phase4" / "wiiboot.sha256"
CONTROLS_FEATURES = ROOT / "builds" / "controls-phase4"
AUDIO_MARKER = ROOT / "builds" / "audio-phase5" / "wiiboot.sha256"


def _matches_build(marker):
    """Only allow experimental controls when the exact rebuilt exe is in use."""
    if not marker.is_file() or not EXE.is_file():
        return False
    try:
        expected = marker.read_text(encoding="ascii").strip().lower()
        if len(expected) != 64:
            return False
        digest = hashlib.sha256()
        with EXE.open("rb") as fh:
            for block in iter(lambda: fh.read(1024 * 1024), b""):
                digest.update(block)
        return digest.hexdigest() == expected
    except OSError:
        return False


# TLS-RUNTIME-FEATURE-PROBE-v086
# Read capability signatures from the actual linked native executable.
# Unlike historical SHA markers, this keeps working after audio-only rebuilds.
# On unknown or unverified runtimes, each optional feature fails closed.
import tls_runtime_features as _tls_feature_probe

def runtime_feature_report():
    return _tls_feature_probe.detect(EXE, ROOT)

def _runtime_has(feature_name):
    return bool(runtime_feature_report()['features'].get(feature_name, False))

def has_audio_studio_runtime():
    return _runtime_has('audio_studio')


def has_controls_remap():
    return _runtime_has('controller_remap')


def has_smaa():
    return _runtime_has('smaa')


def has_fsr1():
    return _runtime_has('fsr1')

def has_cas():
    return _runtime_has('cas')


def has_postprocess_staging():
    return _runtime_has('postprocess_staging')


def has_fxaa():
    return _runtime_has('fxaa')



def has_graphics_phase1():
    return _runtime_has('texture_filters')



DEFAULT = {
    "resolution": "1280x720", "scale": "Auto", "aspect": "16:9",
    "graphics_api": "OpenGL",
    "fullscreen": False, "language": "Default", "frames_ahead": "2",
    "audio": True, "audio_mute": False, "master_volume": "100",
    "audio_device": "System Default", "audio_debug": False,  # TLS-AUDIO-V085
    "input": "Auto", "face_buttons": "Position",
    "dead_zone": 0.15, "preload": True, "perf": False,
    "texture_filter": "Original", "anisotropy": "Off", "antialiasing": "Off",
    "postprocess_test": True,  # Always enabled from the normal GUI; legacy is developer-only.
    "cas_enabled": False, "cas_strength": "50",
    "fsr1_mode": "Off", "fsr1_sharpness": "30",
}
RESOLUTIONS = ["854x480", "960x540", "1280x720", "1600x900", "1920x1080",
               "2560x1440", "3200x1800", "3840x2160"]
LANGUAGES = {"Default": None, "English": "en", "French": "fr", "Spanish": "es",
             "German": "de", "Italian": "it", "Dutch": "nl", "Japanese": "ja"}

# WiiKit's built-in keyboard/mouse defaults, copied here so we can create
# editable mappings before a game is launched for the first time.
DEFAULT_KEYS = """# Wii Remote keyboard/mouse mappings (SDL3 scancode names)
A     = Return, Keypad Enter, Mouse Left
B     = Backspace, Mouse Right
Up    = W, Up
Down  = S, Down
Left  = A, Left
Right = D, Right
Plus  = Tab
Minus = Q
1     = 1
2     = 2
Shake = Space, Mouse Middle

[Classic Controller]
# A pad also works with this setup. These are keyboard/mouse overrides.
Input        = Auto
Face Buttons = Position
Dead Zone    = 0.15
A     = Return, Space
B     = Backspace, C
X     = R
Y     = F
L     = Left Shift
R     = E
ZL    = Mouse Right
ZR    = Mouse Left
Plus  = Tab
Minus = Q
Home  = H
Up    = Up
Down  = Down
Left  = Left
Right = Right
Left Stick Up    = W
Left Stick Down  = S
Left Stick Left  = A
Left Stick Right = D
Right Stick Up    =
Right Stick Down  =
Right Stick Left  =
Right Stick Right =
"""

COLORS = {"bg": "#10151D", "card": "#19222E", "entry": "#24303D",
          "fg": "#F4F6FA", "muted": "#A8B5C4", "blue": "#70B6FD",
          "active": "#1B80DC", "border": "#344457", "green": "#64D3A7"}


def load_settings():
    settings = DEFAULT.copy()
    if CONFIG.exists():
        try:
            data = json.loads(CONFIG.read_text(encoding="utf-8"))
            if isinstance(data, dict):
                settings.update({k: v for k, v in data.items() if k in DEFAULT})
        except (OSError, ValueError):
            pass
    # Older settings.json may contain false. The GUI no longer exposes this toggle.
    settings["postprocess_test"] = True
    if settings["graphics_api"] not in ("OpenGL", "Vulkan"):
        settings["graphics_api"] = "OpenGL"
    return settings


def write_settings(settings):
    LAUNCHER_DIR.mkdir(parents=True, exist_ok=True)
    tmp = CONFIG.with_suffix(".json.tmp")
    tmp.write_text(json.dumps(settings, indent=2), encoding="utf-8")
    tmp.replace(CONFIG)


def validate_settings(s):
    if s.get("graphics_api", "OpenGL") not in ("OpenGL", "Vulkan"):
        raise ValueError("Choose an implemented graphics API.")
    if not re.fullmatch(r"\d{3,5}x\d{3,5}", str(s["resolution"])):
        raise ValueError("Select a valid window resolution.")
    w, h = map(int, s["resolution"].split("x"))
    if not (640 <= w <= 7680 and 480 <= h <= 4320):
        raise ValueError("Window resolution must be between 640x480 and 7680x4320.")
    if s["scale"] not in ("Auto", "1x", "2x", "3x", "4x", "5x", "6x"):
        raise ValueError("Internal scale must be Auto or 1x–6x.")
    if s["aspect"] not in ("16:9", "4:3"):
        raise ValueError("Select a valid aspect ratio.")
    if not str(s["master_volume"]).isdigit() or not 0 <= int(s["master_volume"]) <= 100:
        raise ValueError("Master volume must be between 0 and 100.")
    if not isinstance(s["audio_device"], str) or len(s["audio_device"]) > 255:
        raise ValueError("Invalid audio output device selection.")
    if s["input"] not in ("Auto", "Gamepad", "Keyboard"):
        raise ValueError("Select a valid input mode.")
    if s["face_buttons"] not in ("Position", "Label"):
        raise ValueError("Select a valid face-button layout.")
    if s["texture_filter"] not in ("Original", "Bilinear", "Trilinear"):
        raise ValueError("Select a valid texture filter mode.")
    if s["anisotropy"] not in ("Off", "2x", "4x", "8x", "16x"):
        raise ValueError("Select a valid anisotropic filtering level.")
    if s["fsr1_mode"] not in ("Off", "Ultra Quality", "Quality", "Balanced", "Performance"):
        raise ValueError("Select a valid FSR 1 quality mode.")
    if not str(s["fsr1_sharpness"]).isdigit() or not 0 <= int(s["fsr1_sharpness"]) <= 100:
        raise ValueError("FSR 1 sharpening must be between 0 and 100.")
    if type(s["cas_enabled"]) is not bool:
        raise ValueError("CAS mode must be On or Off.")
    if not str(s["cas_strength"]).isdigit() or not 0 <= int(s["cas_strength"]) <= 100:
        raise ValueError("CAS strength must be between 0 and 100.")
    if type(s["postprocess_test"]) is not bool:
        raise ValueError("Experimental presentation path must be On or Off.")
    if s["antialiasing"] not in ("Off", "FXAA", "SMAA 1x High"):
        raise ValueError("Select a valid anti-aliasing method.")
    if s["language"] not in LANGUAGES:
        raise ValueError("Select a valid system language.")
    if str(s["frames_ahead"]) not in ("1", "2", "3"):
        raise ValueError("Frames ahead must be 1, 2, or 3.")
    dz = float(s["dead_zone"])
    if not 0.0 <= dz <= 0.9:
        raise ValueError("Controller dead zone must be between 0.0 and 0.9.")


def update_keys(settings):
    """Modify only two Classic settings; preserve the user's own bindings."""
    KEYS.parent.mkdir(parents=True, exist_ok=True)
    old = KEYS.read_text(encoding="utf-8-sig", errors="replace") if KEYS.exists() else DEFAULT_KEYS
    lines = old.splitlines()
    in_classic = False
    found_section = False
    found = set()
    out = []
    face = settings["face_buttons"]
    dz = f"{float(settings['dead_zone']):.2f}"
    additions = {"Face Buttons": face, "Dead Zone": dz}

    def append_missing():
        for key, value in additions.items():
            if key not in found:
                out.append(f"{key} = {value}")

    for line in lines:
        stripped = line.strip()
        if stripped.startswith("[") and "]" in stripped:
            if in_classic:
                append_missing()
            in_classic = stripped[1:stripped.index("]")].strip().lower() in ("classic controller", "classic")
            found_section = found_section or in_classic
        if in_classic and "=" in stripped and not stripped.startswith("#"):
            key = stripped.split("=", 1)[0].strip()
            for target, value in additions.items():
                if key.lower() == target.lower():
                    line = f"{target} = {value}"
                    found.add(target)
                    break
        out.append(line)
    if in_classic:
        append_missing()
    if not found_section:
        out.extend(["", "[Classic Controller]", f"Face Buttons = {face}", f"Dead Zone = {dz}"])
    new = "\n".join(out) + "\n"
    if new != old:
        if KEYS.exists():
            BACKUPS.mkdir(parents=True, exist_ok=True)
            stamp = dt.datetime.now().strftime("%Y%m%d-%H%M%S-%f")
            (BACKUPS / f"keys-{stamp}.txt").write_text(old, encoding="utf-8")
        KEYS.write_text(new, encoding="utf-8")


def find_sdl_bin():
    p = ROOT / "dependencies" / "SDL3"
    bins = sorted(p.glob("SDL3-*/x86_64-w64-mingw32/bin/SDL3.dll"), reverse=True)
    if bins:
        return bins[0].parent
    other = list(p.rglob("SDL3.dll")) if p.exists() else []
    return other[0].parent if other else None


def check_required():
    required = [EXE, EXTRACT / "sys" / "main.dol", EXTRACT / "files", SYMBOLS,
                FONTS / "font_western.bin", FONTS / "font_japanese.bin"]
    missing = [str(p) for p in required if not p.exists()]
    return missing, find_sdl_bin()


def make_cmd(settings):
    args = [str(EXE), str(EXTRACT), "--symbols", str(SYMBOLS),
            "--nand", str(NAND), "--fonts", str(FONTS),
            "--aspect", settings["aspect"], "--window", settings["resolution"],
            "--frames-ahead", str(settings["frames_ahead"]),
            "--input", {"Auto": "auto", "Gamepad": "pad", "Keyboard": "keyboard"}[settings["input"]],
            "--keys", str(KEYS)]
    if settings["scale"] != "Auto":
        args.extend(["--scale", settings["scale"].replace("x", "")])
    if settings["fullscreen"]:
        args.append("--fullscreen")
    if settings["language"] != "Default":
        args.extend(["--language", LANGUAGES[settings["language"]]])
    if not settings["audio"]:
        args.append("--no-audio")
    if settings["preload"] and SHADER_LIST.exists():
        args.extend(["--shader-list", str(SHADER_LIST)])
    return args


class Launcher(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("The Last Story | PC Recomp Launcher")
        self.geometry("890x690")
        self.minsize(810, 615)
        self.configure(bg=COLORS["bg"])
        self.settings = load_settings()
        self.vars = {}
        for key, value in self.settings.items():
            self.vars[key] = (tk.BooleanVar if isinstance(value, bool) else
                              tk.DoubleVar if isinstance(value, float) else tk.StringVar)(value=value)
        self.proc = None
        self.last_log = None
        self._style()
        self._ui()
        self.after(300, self._refresh)
        self.protocol("WM_DELETE_WINDOW", self._on_close)

    def _style(self):
        st = ttk.Style(self)
        st.theme_use("clam")
        st.configure("App.TFrame", background=COLORS["bg"])
        st.configure("Card.TFrame", background=COLORS["card"])
        st.configure("TNotebook", background=COLORS["bg"], borderwidth=0)
        st.configure("TNotebook.Tab", padding=(18, 10), background=COLORS["card"],
                     foreground=COLORS["muted"], font=("Segoe UI", 10, "bold"))
        st.map("TNotebook.Tab", background=[("selected", COLORS["active"])],
               foreground=[("selected", "#FFFFFF")])
        st.configure("TCombobox", padding=(8, 5), foreground=COLORS["fg"],
                     fieldbackground=COLORS["entry"], background=COLORS["entry"])
        st.map("TCombobox", fieldbackground=[("readonly", COLORS["entry"])],
               foreground=[("readonly", COLORS["fg"])])
        st.configure("TCheckbutton", background=COLORS["card"], foreground=COLORS["fg"],
                     font=("Segoe UI", 10))
        st.map("TCheckbutton", background=[("active", COLORS["card"])])
        st.configure("Accent.TButton", font=("Segoe UI Semibold", 12), padding=(24, 12),
                     foreground="white", background=COLORS["active"])
        st.map("Accent.TButton", background=[("active", "#329BFA"), ("disabled", "#3A5269")])
        st.configure("Flat.TButton", font=("Segoe UI", 10), padding=(12, 7),
                     foreground=COLORS["fg"], background=COLORS["entry"])
        st.map("Flat.TButton", background=[("active", "#32465B")])
        st.configure("Horizontal.TScale", background=COLORS["card"])

    def _label(self, parent, text, *, size=10, color=None, bold=False, **kwargs):
        return tk.Label(parent, text=text, bg=COLORS["card"], fg=color or COLORS["fg"],
                        font=("Segoe UI Semibold" if bold else "Segoe UI", size), **kwargs)

    def _card(self, parent):
        outer = tk.Frame(parent, bg=COLORS["card"], padx=25, pady=19)
        outer.pack(fill="both", expand=True, padx=16, pady=14)
        return outer

    def _row(self, parent, label, widget):
        r = tk.Frame(parent, bg=COLORS["card"])
        r.pack(fill="x", pady=7)
        self._label(r, label, size=10).pack(side="left", anchor="center")
        widget(r).pack(side="right", padx=4)
        return r

    def _combo(self, key, choices, width=22, editable=False):
        return lambda p: ttk.Combobox(p, textvariable=self.vars[key],
                                      values=choices, width=width,
                                      state="normal" if editable else "readonly")

    def _note(self, parent, text):
        self._label(parent, text, size=9, color=COLORS["muted"],
                    justify="left", wraplength=680).pack(anchor="w", pady=(5, 12))

    def _ui(self):
        header = tk.Frame(self, bg=COLORS["bg"], padx=27, pady=22)
        header.pack(fill="x")
        tk.Label(header, text="THE LAST STORY", font=("Segoe UI Semibold", 25),
                 fg=COLORS["fg"], bg=COLORS["bg"]).pack(anchor="w")
        tk.Label(header, text="NTSC-U  •  Native Windows recompilation  •  OpenGL 4.5  •  30 FPS target",
                 font=("Segoe UI", 10), fg=COLORS["muted"], bg=COLORS["bg"]).pack(anchor="w", pady=(4, 0))
        self.tabs = ttk.Notebook(self)
        self.tabs.pack(fill="both", expand=True, padx=12)
        for title, builder in [("PLAY", self._home), ("VIDEO", self._video),
                               ("AUDIO", self._audio), ("CONTROLS", self._controls),
                               ("ADVANCED", self._advanced)]:
            t = ttk.Frame(self.tabs, style="App.TFrame")
            self.tabs.add(t, text=title)
            builder(self._card(t))
        footer = tk.Frame(self, bg=COLORS["bg"], padx=27, pady=14)
        footer.pack(fill="x")
        self.status = tk.Label(footer, text="Checking installation...", anchor="w",
                               fg=COLORS["muted"], bg=COLORS["bg"], font=("Segoe UI", 10))
        self.status.pack(side="left", fill="x", expand=True)
        self.play_button = ttk.Button(footer, text="PLAY THE LAST STORY",
                                      style="Accent.TButton", command=self._play)
        self.play_button.pack(side="right")

    def _home(self, p):
        self._label(p, "Ready for the next chapter", size=17, bold=True).pack(anchor="w", pady=(0, 9))
        self._note(p, "Launches your existing NTSC-U wiiboot.exe. Your saved games remain in the current NAND folder; no game files or recompilation code are modified.")
        self.game_status = self._label(p, "Checking files...", color=COLORS["muted"])
        self.game_status.pack(anchor="w", pady=8)
        row = tk.Frame(p, bg=COLORS["card"])
        row.pack(anchor="w", pady=16)
        ttk.Button(row, text="Open saves folder", style="Flat.TButton",
                   command=lambda: self._open_folder(NAND)).pack(side="left", padx=(0, 8))
        ttk.Button(row, text="View latest log", style="Flat.TButton",
                   command=self._open_log).pack(side="left", padx=(0, 8))
        ttk.Button(row, text="Project folder", style="Flat.TButton",
                   command=lambda: self._open_folder(PROJECT)).pack(side="left")
        self._label(p, "Installed build", size=11, bold=True).pack(anchor="w", pady=(10, 4))
        self._label(p, str(EXE), size=9, color=COLORS["muted"], wraplength=680,
                    justify="left").pack(anchor="w")

    def _video(self, p):
        self._label(p, "Display & rendering", size=15, bold=True).pack(anchor="w")
        self._note(p, "Window size and internal resolution are separate. Auto follows the window height (720p usually selects 2x); explicit scale values use the Wii EFB resolution as their base.")
        self._row(p, "Window resolution", self._combo("resolution", RESOLUTIONS, editable=True))
        self._row(p, "Internal render scale", self._combo("scale", ["Auto", "1x", "2x", "3x", "4x"]))
        self._row(p, "Aspect ratio", self._combo("aspect", ["16:9", "4:3"]))
        self._label(p, "Texture enhancements (experimental)", size=12, bold=True).pack(anchor="w", pady=(10, 3))
        self._row(p, "Texture filtering", self._combo("texture_filter", ["Original", "Bilinear", "Trilinear"]))
        self._row(p, "Anisotropic filtering", self._combo("anisotropy", ["Off", "2x", "4x", "8x", "16x"]))
        self._row(p, "Anti-aliasing", self._combo("antialiasing", ["Off", "FXAA", "SMAA 1x High"]))
        ttk.Checkbutton(p, text="Launch in borderless fullscreen (F11 toggles in game)",
                        variable=self.vars["fullscreen"]).pack(anchor="w", pady=(14, 5))
        self._note(p, "Renderer: OpenGL 4.5. Texture overrides require the optional Phase 1 renderer patch and a successful rebuild; unsupported builds cannot launch with them enabled. FXAA requires Phase 2; SMAA 1x High requires the optional Phase 3 renderer patch. MSAA and Vulkan are not implemented. FPS stays game-controlled at approximately 30.")

    def _audio(self, p):
        self._label(p, "Audio", size=15, bold=True).pack(anchor="w")
        self._note(p, "The current wiikit runtime uses SDL3 audio and exposes only audio on/off. Per-channel audio volume and output-device selection require future runtime work.")
        ttk.Checkbutton(p, text="Enable game audio", variable=self.vars["audio"]).pack(anchor="w", pady=(15, 15))
        ttk.Button(p, text="Open Windows Volume Mixer", style="Flat.TButton",
                   command=lambda: self._system_page("ms-settings:apps-volume")).pack(anchor="w", pady=8)
        ttk.Button(p, text="Open Windows Sound Settings", style="Flat.TButton",
                   command=lambda: self._system_page("ms-settings:sound")).pack(anchor="w", pady=8)
        self._note(p, "Use the Windows mixer to adjust the running game's volume while audio remains enabled.")

    def _controls(self, p):
        self._label(p, "Gamepad & keyboard", size=15, bold=True).pack(anchor="w")
        self._note(p, "This recomp treats compatible PC gamepads as Wii Classic Controllers. Keyboard/mouse bindings live in build/keys.txt and can be edited without recompiling.")
        self._row(p, "Input source", self._combo("input", ["Auto", "Gamepad", "Keyboard"]))
        self._row(p, "Face button mapping", self._combo("face_buttons", ["Position", "Label"]))
        r = tk.Frame(p, bg=COLORS["card"])
        r.pack(fill="x", pady=9)
        self._label(r, "Analog stick dead zone").pack(side="left")
        self._label(r, "0.00–0.90", size=9, color=COLORS["muted"]).pack(side="right", padx=5)
        tk.Scale(p, variable=self.vars["dead_zone"], from_=0.0, to=0.90,
                 resolution=0.01, orient="horizontal", bg=COLORS["card"],
                 fg=COLORS["fg"], troughcolor=COLORS["entry"],
                 highlightthickness=0, length=430).pack(anchor="w", pady=4)
        ttk.Button(p, text="Edit keyboard/mouse bindings (keys.txt)",
                   style="Flat.TButton", command=self._edit_keys).pack(anchor="w", pady=(10, 10))
        self._note(p, "The launcher updates Face Buttons and Dead Zone in keys.txt, making a backup before changing existing bindings. Gamepad button reassignments beyond Position/Label are not yet implemented in wiikit.")

    def _advanced(self, p):
        self._label(p, "Runtime options", size=15, bold=True).pack(anchor="w")
        self._note(p, "Keep these at defaults when testing compatibility. Frame queue depth may affect timing and latency; it is not an FPS selector.")
        self._row(p, "Frames ahead", self._combo("frames_ahead", ["1", "2", "3"]))
        self._row(p, "Console system language", self._combo("language", list(LANGUAGES)))
        ttk.Checkbutton(p, text="Preload known shaders", variable=self.vars["preload"]).pack(anchor="w", pady=(14, 6))
        ttk.Checkbutton(p, text="Log renderer performance (WIIKIT_PERF)",
                        variable=self.vars["perf"]).pack(anchor="w", pady=5)
        row = tk.Frame(p, bg=COLORS["card"])
        row.pack(anchor="w", pady=(16, 4))
        ttk.Button(row, text="Save settings", style="Flat.TButton", command=self._save).pack(side="left", padx=(0, 8))
        ttk.Button(row, text="Reset launcher settings", style="Flat.TButton",
                   command=self._reset).pack(side="left")
        self._note(p, "Settings are stored in Launcher/settings.json locally. Game save data and the shader cache stay in the original build folder.")

    def _current(self):
        s = {k: v.get() for k, v in self.vars.items()}
        validate_settings(s)
        return s

    def _save(self):
        try:
            s = self._current()
            write_settings(s)
            self.settings = s
            self.status.configure(text="Settings saved locally")
            return True
        except (OSError, ValueError) as exc:
            messagebox.showerror("Unable to save settings", str(exc), parent=self)
            return False

    def _reset(self):
        if not messagebox.askyesno("Reset launcher", "Restore launcher options to defaults? Your saves and game files will not be affected.", parent=self):
            return
        for k, v in DEFAULT.items():
            self.vars[k].set(v)
        self._save()

    def _edit_keys(self):
        try:
            if not KEYS.exists():
                KEYS.parent.mkdir(parents=True, exist_ok=True)
                KEYS.write_text(DEFAULT_KEYS, encoding="utf-8")
            if sys.platform == "win32":
                subprocess.Popen(["notepad.exe", str(KEYS)])
            else:
                messagebox.showinfo("Keyboard bindings", f"Edit {KEYS}", parent=self)
        except OSError as exc:
            messagebox.showerror("Can't edit bindings", str(exc), parent=self)

    def _open_folder(self, p):
        p.mkdir(parents=True, exist_ok=True)
        if sys.platform == "win32":
            os.startfile(str(p))
        else:
            messagebox.showinfo("Folder", str(p), parent=self)

    def _system_page(self, uri):
        try:
            if sys.platform == "win32":
                os.startfile(uri)
            else:
                raise OSError("Windows settings are available on Windows only")
        except OSError as exc:
            messagebox.showinfo("Windows settings", str(exc), parent=self)

    def _open_log(self):
        if not self.last_log:
            logs = sorted(LOGS.glob("launcher-*.log"), reverse=True) if LOGS.exists() else []
            if logs:
                self.last_log = logs[0]
        if not self.last_log or not self.last_log.exists():
            messagebox.showinfo("Log", "No launcher session log yet.", parent=self)
            return
        if sys.platform == "win32":
            subprocess.Popen(["notepad.exe", str(self.last_log)])
        else:
            messagebox.showinfo("Log", str(self.last_log), parent=self)

    def _refresh(self):
        missing, sdl = check_required()
        if not sdl:
            missing.append("SDL3.dll in this installation")
        if missing:
            self.game_status.configure(text=f"Installation needs attention ({len(missing)} item(s) missing)",
                                       fg="#FFCB91")
            self.status.configure(text="Missing files — click Play to see details")
        else:
            self.game_status.configure(text="Windows build + game files + SDL3 detected", fg=COLORS["green"])
            if self.proc is None:
                self.status.configure(text="Ready to play  •  saves and logs stay here")
        if self.proc is not None:
            try:
                code = self.proc.poll()
            except Exception:
                code = None
            if code is not None:
                self.proc = None
                self.play_button.configure(state="normal")
                self.status.configure(text=f"Game closed (exit code {code}) — log saved locally")
        self.after(1200, self._refresh)

    def _play(self):
        if self.proc is not None:
            return
        missing, sdl = check_required()
        if not sdl:
            missing.append("SDL3.dll (64-bit MinGW build)")
        if missing:
            messagebox.showerror("Missing runtime files", "Check these paths before launching:\n\n" +
                                 "\n".join(missing), parent=self)
            return
        try:
            s = self._current()
            write_settings(s)
            self.settings = s
            update_keys(s)
            LOGS.mkdir(parents=True, exist_ok=True)
            RUN_DIR.mkdir(parents=True, exist_ok=True)
            NAND.mkdir(parents=True, exist_ok=True)
            TEMP.mkdir(parents=True, exist_ok=True)
            stamp = dt.datetime.now().strftime("%Y%m%d-%H%M%S-%f")
            self.last_log = LOGS / f"launcher-{stamp}.log"
            env = os.environ.copy()
            env["PATH"] = str(sdl) + os.pathsep + env.get("PATH", "")
            env["TEMP"] = env["TMP"] = str(TEMP)
            if s["texture_filter"] != "Original" or s["anisotropy"] != "Off":
                if not has_graphics_phase1():
                    raise ValueError("Texture enhancements require the Phase 1 renderer patch and successful build. Run Build-GraphicsPhase1.ps1 first, or switch Texture filtering to Original and Anisotropic filtering to Off.")
            env["TLS_TEXTURE_FILTER"] = s["texture_filter"].lower()
            env["TLS_ANISOTROPY"] = s["anisotropy"].replace("x", "") if s["anisotropy"] != "Off" else "1"
            if s["antialiasing"] == "FXAA" and not has_fxaa():
                raise ValueError("FXAA requires a successful Phase 2 renderer build. Run FXAA_Phase2\\Build-FXAA.ps1, or set anti-aliasing to Off.")
            if s["antialiasing"] == "SMAA 1x High" and not has_smaa():
                raise ValueError("SMAA 1x High requires a successfully compiled Phase 3 build. Run TLS_SMAA_Phase3\\Build-SMAA.ps1, or select Off.")
            env["TLS_FXAA"] = "1" if s["antialiasing"] == "FXAA" else "0"
            env["TLS_SMAA"] = "1" if s["antialiasing"] == "SMAA 1x High" else "0"
            if s["perf"]:
                env["WIIKIT_PERF"] = "1"
            else:
                env.pop("WIIKIT_PERF", None)
            args = make_cmd(s)
            flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
            with self.last_log.open("w", encoding="utf-8") as log:
                log.write(f"The Last Story launcher {APP_VERSION}\n")
                log.write("Command: " + subprocess.list2cmdline(args) + "\n\n")
                log.flush()
                self.proc = subprocess.Popen(args, cwd=str(RUN_DIR), env=env,
                                             stdin=subprocess.DEVNULL, stdout=log,
                                             stderr=subprocess.STDOUT, creationflags=flags)
            self.play_button.configure(state="disabled")
            self.status.configure(text="Game running — close the game window when finished")
            self.tabs.select(0)
        except (OSError, ValueError, subprocess.SubprocessError) as exc:
            self.proc = None
            messagebox.showerror("Launch failed", str(exc), parent=self)

    def _on_close(self):
        if self.proc is not None:
            if not messagebox.askyesno("Close the launcher?",
                                       "The game will remain running if you close the launcher. Continue?",
                                       parent=self):
                return
        self.destroy()


if __name__ == "__main__":
    try:
        Launcher().mainloop()
    except tk.TclError as exc:
        print("The GUI could not start:", exc, file=sys.stderr)
        sys.exit(1)
