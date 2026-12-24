"""The Last Story — unified native Windows PC launcher.

A presentation-only front end for the established native wiikit executable.
It retains the tested runtime launch logic, compiled-capability checks and existing
settings.json, game assets, NAND saves, and shader cache.

Runtime dependencies: Python 3.9+, standard library tkinter. No pip packages.
Artwork: in-game screenshot supplied by the player; may be replaced.
"""
from __future__ import annotations

import datetime as dt
import json
import os
from pathlib import Path
import subprocess
import sys
import tkinter as tk
from tkinter import messagebox, ttk, simpledialog

import tls_diagnostics as diagnostics
import tls_runtime_features as bloom_features
import tls_launcher_core as core
import tls_graphics_launch as graphics_launch
import tls_nand_backup
import tls_controller_studio as studio
import tls_keyboard_studio as kb

BASE_RELEASE = "0.1.0"
RELEASE_VERSION = "0.1.1"
RELEASE_CANDIDATE = "v0.1.1-opt-test-6r-startup-recovery"
RELEASE_SOURCE_SHA256 = "cd08958441f6b7c9ecddcde51b73b0b284b077a99f43bf832e61d84a6dc73ce1"

def installed_release(project):
    """Display the installed release once at startup; never change the runtime."""
    early = project / "build" / "unified-graphics-r2"
    try:
        data = json.loads((early / "Early-Integration.json").read_text(encoding="utf-8"))
    except FileNotFoundError:
        return BASE_RELEASE
    except (OSError, ValueError, TypeError):
        return "unknown"
    if not isinstance(data, dict):
        return "unknown"
    if data.get("optimization_candidate") != RELEASE_CANDIDATE:
        return BASE_RELEASE
    # The original full RC1 recorded 6R and its source hash, but not the
    # release_version key. Its completed-build marker identifies that path.
    explicit = data.get("release_version") in ("0.1.1-rc1", RELEASE_VERSION)
    if not explicit:
        try:
            explicit = (data.get("release_version") is None and
                (project.parent / "BUILD-COMPLETED-NOT-HARDWARE-VERIFIED.txt").read_text(encoding="utf-8").startswith("v0.1.1 RC1 source build completed;"))
        except OSError:
            explicit = False
    if not explicit:
        return "unknown"
    if data.get("source_manifest_sha256") != RELEASE_SOURCE_SHA256:
        return "unknown"
    try:
        runtime = graphics_launch.resolve_runtime(project, "Vulkan")
        if runtime.executable.resolve() != (early / "wiiboot.exe").resolve():
            return "unknown"
    except (OSError, ValueError, TypeError, KeyError):
        return "unknown"
    return RELEASE_VERSION

# THE LAST STORY / FIELD NOTES — hand-built, screenshot-led visual language.
# Keep the established launcher settings and runtime behavior intact.
PALETTE = {
    "bg": "#0C1316", "sidebar": "#111B1F", "surface": "#19252A",
    "surface2": "#243238", "border": "#34464A", "gold": "#D2A878",
    "gold_hover": "#E6BE90", "white": "#F0E7D8", "muted": "#A6B3B5",
    "dim": "#7F9197", "green": "#A7C8B5", "bad": "#D98572",
    "red": "#AD6054", "night": "#080E10", "faint": "#5C7177",
}


SSAO_MODES = {"Off": "off", "On": "preview", "Scene Mask (For debugging)": "mask"}
SSAO_LEGACY_LABELS = {"SSAO preview": "On", "Scene mask": "Scene Mask (For debugging)"}

def normalize_ssao_label(value):
    if not isinstance(value, str):
        return "Off"
    value = SSAO_LEGACY_LABELS.get(value, value)
    return value if value in SSAO_MODES else "Off"

FONT = "Segoe UI"
SERIF = "Georgia"
NAV = [
    ("home", "OVERVIEW", "01"),
    ("display", "DISPLAY", "02"),
    ("graphics", "GRAPHICS", "03"),
    ("audio", "AUDIO", "04"),
    ("controls", "CONTROLS", "05"),
    ("advanced", "SYSTEM", "06"),
    ("diagnostics", "DIAGNOSTICS", "07"),
]


class PremiumLauncher(tk.Tk):
    def __init__(self):
        super().__init__()
        self.release_version = installed_release(core.PROJECT)
        self.title(f"The Last Story — v{self.release_version} Native PC Launcher")
        if (core.ROOT / "ISOLATED-LAUNCHER-TEST.json").is_file():
            self.title(self.title() + " — ISOLATED TEST (separate saves)")
        # Keep the launcher usable on 1080p displays with Windows scaling.
        self.minsize(920, 610)
        screen_w, screen_h = self.winfo_screenwidth(), self.winfo_screenheight()
        width = min(1200, max(920, screen_w - 100))
        height = min(830, max(610, screen_h - 100))
        self.geometry(f"{width}x{height}")
        self.configure(bg=PALETTE["bg"])
        try:
            self.iconbitmap(str(core.LAUNCHER_DIR / "assets" / "tls.ico"))
        except tk.TclError:
            pass
        self.settings = core.load_settings()
        self.pad_profiles = studio.Profiles(core.LAUNCHER_DIR / "controller_profiles.json")
        _, padbin = core.check_required()
        self.pad_probe = studio.GamepadProbe(padbin / "SDL3.dll" if padbin else None)
        self.vars = {}
        self._bloom_file=core.LAUNCHER_DIR / "bloom_settings.json"
        self._bloom_saved={"mode":"Wii Original","intensity":100}
        try:
            payload=json.loads(self._bloom_file.read_text(encoding="utf-8"))
            if payload.get("mode") in ("Wii Original","Enhanced High","Enhanced Ultra"):
                self._bloom_saved["mode"]=payload["mode"]
            self._bloom_saved["intensity"]=max(0,min(200,int(payload.get("intensity",100))))
        except (OSError,ValueError,TypeError,AttributeError): pass
        self.dirty = False
        self.current_page = "home"
        self.last_log = None
        self.proc = None
        self.diag_session = None
        self.diag_mode = tk.StringVar(value="Detailed")
        self.nav_buttons = {}
        self._refresh_job = None
        for key, value in self.settings.items():
            klass = (tk.BooleanVar if isinstance(value, bool) else
                     tk.DoubleVar if isinstance(value, float) else tk.StringVar)
            v = klass(value=value)
            self.vars[key] = v
            v.trace_add("write", self._mark_dirty)
        self.vars["bloom_mode"]=tk.StringVar(value=self._bloom_saved["mode"])
        self.vars["bloom_intensity"]=tk.IntVar(value=self._bloom_saved["intensity"])
        self.vars["bloom_mode"].trace_add("write",self._mark_dirty)
        self.vars["bloom_intensity"].trace_add("write",self._mark_dirty)
        # TLS-LAUNCHER-RENDERER-EXTRAS-V1: separate optional runtime settings,
        # not added to core.settings.json or passed to core.validate_settings().
        self._renderer_extras_file = core.LAUNCHER_DIR / "renderer_extras.json"
        extras = {}
        try:
            extras = json.loads(self._renderer_extras_file.read_text(encoding="utf-8"))
            if not isinstance(extras, dict):
                extras = {}
        except (OSError, ValueError, TypeError):
            pass
        self.vars["self_shadow_enabled"] = tk.BooleanVar(value=extras.get("self_shadow_enabled") is True)
        # TLS_MSAA_EXISTING_GUI_4X_8X_V1: decode all supported persisted sample counts.
        self.vars["msaa_samples"] = tk.StringVar(
            value={2: "2x", 4: "4x", 8: "8x"}.get(extras.get("msaa_samples"), "Off"))
        fog_saved = extras.get("fog_quality", "Original")
        self.vars["fog_quality"] = tk.StringVar(value=fog_saved if fog_saved in ("Original", "High", "Ultra") else "Original")
        dof_saved = extras.get("dof_quality", "Original")
        self.vars["dof_quality"] = tk.StringVar(value=dof_saved if dof_saved in ("Original", "High") else "Original")
        self.vars["dof_quality"].trace_add("write", self._mark_dirty)
        self.vars["self_shadow_enabled"].trace_add("write", self._mark_dirty)
        # TLS_SSAO_PREVIEW_GUI_V0: kept in renderer_extras.json, not core settings.
        saved_ssao=extras.get("ssao_mode", "Off")
        self.vars["ssao_mode"]=tk.StringVar(value=normalize_ssao_label(saved_ssao))
        self.vars["ssao_mode"].trace_add("write", self._mark_dirty)
        self.vars["msaa_samples"].trace_add("write", self._mark_dirty)
        self.vars["fog_quality"].trace_add("write", self._mark_dirty)
        # TLS_SHADER_FAST_V1: separate preference, not in core settings.json.
        self._shader_prep_file = core.LAUNCHER_DIR / "shader_preparation_mode.txt"
        try:
            choice = self._shader_prep_file.read_text(encoding="utf-8").strip()
        except OSError:
            choice = "Full (existing smoothness)"
        valid = ("Full (existing smoothness)", "Balanced (1024 shaders)", "Fast (512 shaders)")
        self.shader_prep_mode = tk.StringVar(value=choice if choice in valid else valid[0])
        self.shader_prep_mode.trace_add("write", self._mark_dirty)
        self._init_style()
        self._layout()
        self._show("controls" if "--controls" in sys.argv else "home")
        self.after(400, self._refresh)
        self.protocol("WM_DELETE_WINDOW", self._close)
        self.bind_all("<Control-s>", lambda _event: self._save())
        self.bind_all("<Control-Return>", lambda _event: self._play())

    def _init_style(self):
        style = ttk.Style(self)
        style.theme_use("clam")
        style.configure("TLS.TCombobox", borderwidth=0, relief="flat",
                        fieldbackground=PALETTE["surface2"],
                        background=PALETTE["surface2"],
                        foreground=PALETTE["white"], arrowcolor=PALETTE["gold"],
                        padding=(12, 9), font=(FONT, 11))
        style.map("TLS.TCombobox",
                  fieldbackground=[("readonly", PALETTE["surface2"])],
                  foreground=[("readonly", PALETTE["white"])],
                  selectbackground=[("readonly", PALETTE["surface2"])])
        style.configure("TLS.TCheckbutton", background=PALETTE["surface"],
                        foreground=PALETTE["white"], font=(FONT, 11),
                        padding=4)
        style.map("TLS.TCheckbutton", background=[("active", PALETTE["surface"])],
                  foreground=[("disabled", PALETTE["dim"])])
        style.configure("TLS.Horizontal.TScale", background=PALETTE["surface"],
                        troughcolor=PALETTE["surface2"])
        style.configure("TLS.Vertical.TScrollbar", gripcount=0,
                        background=PALETTE["surface2"], troughcolor=PALETTE["night"],
                        bordercolor=PALETTE["border"], arrowcolor=PALETTE["gold"],
                        lightcolor=PALETTE["surface2"], darkcolor=PALETTE["surface2"])
        style.configure("TLSInput.TNotebook", background=PALETTE["bg"], borderwidth=0)
        style.configure("TLSInput.TNotebook.Tab", padding=(18, 9),
                        background=PALETTE["surface2"], foreground=PALETTE["muted"],
                        font=(FONT, 10, "bold"))
        style.map("TLSInput.TNotebook.Tab",
                  background=[("selected", PALETTE["surface"])],
                  foreground=[("selected", PALETTE["gold"])])

    def _mark_dirty(self, *_):
        if not hasattr(self, "save_status"):
            return
        self.dirty = True
        self.save_status.configure(text="UNSAVED SETTINGS", fg=PALETTE["gold"])

    def label(self, parent, text, size=11, color="white", weight="normal",
              bg="surface", font=None, **kw):
        return tk.Label(parent, text=text, font=(font or FONT, size, weight),
                        fg=PALETTE.get(color, color), bg=PALETTE.get(bg, bg), **kw)

    def _button(self, parent, text, command, *, accent=False, width=None, pady=10):
        b = tk.Button(parent, text=text, command=command, relief="flat", bd=0,
                      cursor="hand2", padx=22, pady=pady,
                      font=(FONT, 10, "bold"),
                      bg=PALETTE["gold"] if accent else PALETTE["surface2"],
                      fg=PALETTE["bg"] if accent else PALETTE["white"],
                      activebackground=PALETTE["gold_hover"] if accent else "#31362F",
                      activeforeground=PALETTE["bg"] if accent else PALETTE["white"],
                      highlightthickness=0, width=width)
        if accent:
            b.bind("<Enter>", lambda _ev: b.configure(bg=PALETTE["gold_hover"]))
            b.bind("<Leave>", lambda _ev: b.configure(bg=PALETTE["gold"]))
        else:
            b.bind("<Enter>", lambda _ev: b.configure(bg="#31362F"))
            b.bind("<Leave>", lambda _ev: b.configure(bg=PALETTE["surface2"]))
        return b

    def _layout(self):
        # An art-book masthead and horizontal chapter navigation, not a settings sidebar.
        mast = tk.Frame(self, bg=PALETTE["night"], height=104)
        mast.pack(fill="x")
        mast.pack_propagate(False)
        tk.Frame(mast, bg=PALETTE["red"], width=6).pack(side="left", fill="y")
        emblem = tk.Canvas(mast, width=68, height=76, bg=PALETTE["night"],
                           bd=0, highlightthickness=0)
        emblem.pack(side="left", padx=(26, 11), pady=13)
        # Hand-drawn sword / sunburst mark: UI geometry, not AI artwork.
        emblem.create_oval(9, 12, 59, 63, outline=PALETTE["faint"], width=1)
        emblem.create_line(34, 5, 34, 63, fill=PALETTE["gold"], width=2)
        emblem.create_polygon(34, 6, 29, 17, 39, 17, fill=PALETTE["gold"])
        emblem.create_line(17, 38, 51, 38, fill=PALETTE["gold"], width=3)
        emblem.create_line(34, 62, 25, 70, 43, 70, 34, 62, fill=PALETTE["gold"], width=1)
        emblem.create_line(13, 19, 57, 59, fill=PALETTE["faint"])
        emblem.create_line(13, 59, 57, 19, fill=PALETTE["faint"])
        mast_title = tk.Frame(mast, bg=PALETTE["night"])
        mast_title.pack(side="left", anchor="center", pady=15)
        self.label(mast_title, "THE LAST STORY", 25, "white", bg="night", font=SERIF).pack(anchor="w")
        self.label(mast_title, f"NATIVE PC EDITION     /     v{self.release_version}", 9, "gold", "bold", bg="night").pack(anchor="w", pady=(2, 0))
        mast_right = tk.Frame(mast, bg=PALETTE["night"])
        mast_right.pack(side="right", padx=26, anchor="center")
        self.label(mast_right, "OPENGL / VULKAN", 12, "white", "bold", bg="night").pack(anchor="e")
        self.label(mast_right, "SLSEXJ  /  30 FPS ORIGINAL TIMING", 9, "dim", bg="night").pack(anchor="e", pady=(4, 0))

        navline = tk.Frame(self, bg=PALETTE["sidebar"], height=55)
        navline.pack(fill="x")
        navline.pack_propagate(False)
        self.nav_buttons = {}
        for page, title, number in NAV:
            slot = tk.Frame(navline, bg=PALETTE["sidebar"])
            slot.pack(side="left", fill="both", expand=True)
            button = tk.Button(slot, text=title, command=lambda p=page: self._show(p),
                               font=(FONT, 10, "bold"), relief="flat", bd=0, pady=14,
                               highlightthickness=0, cursor="hand2", bg=PALETTE["sidebar"],
                               fg=PALETTE["muted"], activebackground=PALETTE["surface2"],
                               activeforeground=PALETTE["white"])
            button.pack(fill="both", expand=True)
            accent = tk.Frame(slot, bg=PALETTE["sidebar"], height=3)
            accent.pack(fill="x", side="bottom")
            self.nav_buttons[page] = (button, accent)
        tk.Frame(self, bg=PALETTE["border"], height=1).pack(fill="x")

        # Permanent action bar: save/play are never lost when scrolling settings.
        footer = tk.Frame(self, bg=PALETTE["night"], padx=29, pady=15)
        footer.pack(side="bottom", fill="x")
        tk.Frame(self, bg=PALETTE["border"], height=1).pack(side="bottom", fill="x")
        self.footer_left = tk.Frame(footer, bg=PALETTE["night"])
        self.footer_left.pack(side="left", fill="both", expand=True)
        self.status = self.label(self.footer_left, "Checking installation...", 10, "muted", bg="night")
        self.status.pack(anchor="w")
        self.save_status = self.label(self.footer_left, "SETTINGS LOADED", 9, "dim", bg="night")
        self.save_status.pack(anchor="w", pady=(4, 0))
        self.play_button = self._button(footer, "▶  BEGIN / CONTINUE", self._play, accent=True, pady=14)
        self.play_button.pack(side="right", padx=(14, 0))
        self.save_button = self._button(footer, "SAVE CHANGES", self._save, pady=14)
        self.save_button.pack(side="right")

        # Independent scroll region for every page.
        self.right = tk.Frame(self, bg=PALETTE["bg"])
        self.right.pack(side="top", fill="both", expand=True)
        self.top = tk.Frame(self.right, bg=PALETTE["bg"], padx=34, pady=17)
        self.top.pack(fill="x")
        self.top_title = self.label(self.top, "", 24, "white", font=SERIF, bg="bg")
        self.top_title.pack(side="left", anchor="w")
        self.top_eyebrow = self.label(self.top, "", 9, "gold", "bold", bg="bg")
        self.top_eyebrow.pack(side="right", padx=(10, 2))
        tk.Frame(self.right, bg=PALETTE["border"], height=1).pack(fill="x", padx=32)
        page_area = tk.Frame(self.right, bg=PALETTE["bg"])
        page_area.pack(side="top", fill="both", expand=True, padx=(30, 18), pady=(13, 12))
        self.content_canvas = tk.Canvas(page_area, bg=PALETTE["bg"], bd=0, highlightthickness=0)
        scroll = ttk.Scrollbar(page_area, orient="vertical", command=self.content_canvas.yview,
                               style="TLS.Vertical.TScrollbar")
        self.content_canvas.configure(yscrollcommand=scroll.set)
        scroll.pack(side="right", fill="y")
        self.content_canvas.pack(side="left", fill="both", expand=True)
        self.content = tk.Frame(self.content_canvas, bg=PALETTE["bg"])
        self.content_window = self.content_canvas.create_window((0, 0), window=self.content, anchor="nw")
        self.content.bind("<Configure>", self._resize_scrollregion)
        self.content_canvas.bind("<Configure>", self._resize_content_width)
        self.bind_all("<MouseWheel>", self._scroll_page_with_wheel, add="+")
        self.bind_all("<Button-4>", self._scroll_page_with_wheel, add="+")
        self.bind_all("<Button-5>", self._scroll_page_with_wheel, add="+")

    def _resize_scrollregion(self, _event=None):
        self.content_canvas.configure(scrollregion=self.content_canvas.bbox("all"))

    def _resize_content_width(self, event):
        self.content_canvas.itemconfigure(self.content_window, width=event.width)
        self._resize_scrollregion()

    def _scroll_page_with_wheel(self, event):
        # Do not hijack wheel events over the sidebar, footer, or comboboxes.
        canvas = self.content_canvas
        if not canvas.winfo_exists():
            return
        x, y = self.winfo_pointerxy()
        if not (canvas.winfo_rootx() <= x < canvas.winfo_rootx() + canvas.winfo_width()
                and canvas.winfo_rooty() <= y < canvas.winfo_rooty() + canvas.winfo_height()):
            return
        widget = self.winfo_containing(x, y)
        if isinstance(widget, (ttk.Combobox, tk.Listbox, tk.Scale, ttk.Scale)):
            return
        region = canvas.bbox("all")
        if not region or region[3] <= canvas.winfo_height():
            return
        if getattr(event, "num", None) == 4:
            units = -3
        elif getattr(event, "num", None) == 5:
            units = 3
        else:
            units = -int(event.delta / 120) * 3
        if units:
            canvas.yview_scroll(units, "units")
            return "break"

    def _show(self, page):
        self.current_page = page
        for name, (btn, bar) in self.nav_buttons.items():
            active = name == page
            btn.configure(bg=PALETTE["surface2"] if active else PALETTE["sidebar"],
                          fg=PALETTE["gold"] if active else PALETTE["muted"])
            bar.configure(bg=PALETTE["red"] if active else PALETTE["sidebar"])
        for w in self.content.winfo_children():
            w.destroy()
        titles = {"home": "Overview", "display": "Display",
                  "graphics": "Graphics", "audio": "Sound & music",
                  "controls": "Controls", "advanced": "System",
                  "diagnostics": "Diagnostics"}
        self.top_title.configure(text=titles[page])
        number = {name: i + 1 for i, (name, _, _) in enumerate(NAV)}[page]
        self.top_eyebrow.configure(text=f"FIELD NOTES   /   {number:02d}  OF  07")
        getattr(self, f"_page_{page}")()
        self.content_canvas.yview_moveto(0)
        self._resize_scrollregion()

    def _eyebrow(self, text):
        bar = tk.Frame(self.content, bg=PALETTE["bg"])
        bar.pack(fill="x", pady=(0, 13))
        tk.Frame(bar, bg=PALETTE["red"], width=25, height=2).pack(side="left", padx=(0, 12), pady=7)
        self.label(bar, text.upper(), 9, "gold", "bold", bg="bg").pack(side="left")

    def _panel(self, parent=None, *, padding=22):
        outer = tk.Frame(parent or self.content, bg=PALETTE["surface"],
                         highlightbackground=PALETTE["border"], highlightthickness=1)
        inner = tk.Frame(outer, bg=PALETTE["surface"], padx=padding, pady=padding)
        inner.pack(fill="both", expand=True)
        return outer, inner

    def _panel_heading(self, parent, title, desc=None):
        self.label(parent, title, 17, "white", font=SERIF).pack(anchor="w")
        tk.Frame(parent, bg=PALETTE["red"], width=38, height=2).pack(anchor="w", pady=(8, 9))
        if desc:
            self.label(parent, desc, 10, "muted", wraplength=710, justify="left").pack(anchor="w", pady=(0, 13))

    def _setting(self, parent, title, helptext, var, choices, *, editable=False):
        row = tk.Frame(parent, bg=PALETTE["surface"], pady=12)
        row.pack(fill="x")
        left = tk.Frame(row, bg=PALETTE["surface"])
        left.pack(side="left", fill="x", expand=True)
        self.label(left, title, 11, "white", "bold").pack(anchor="w")
        self.label(left, helptext, 9, "muted", wraplength=430, justify="left").pack(anchor="w", pady=(3, 0))
        combo = ttk.Combobox(row, textvariable=self.vars[var], values=choices,
                             state="normal" if editable else "readonly", style="TLS.TCombobox", width=20)
        combo.pack(side="right", padx=(15, 0))
        tk.Frame(parent, bg=PALETTE["border"], height=1).pack(fill="x")

    def _checkrow(self, parent, key, text, note=None):
        row = tk.Frame(parent, bg=PALETTE["surface"], pady=8)
        row.pack(fill="x")
        ttk.Checkbutton(row, text=text, variable=self.vars[key], style="TLS.TCheckbutton").pack(anchor="w")
        if note:
            self.label(row, note, 9, "muted", wraplength=660, justify="left").pack(anchor="w", padx=24, pady=(1, 0))

    def _card(self, parent, title, main, detail, *, badge=None):
        c = tk.Frame(parent, bg=PALETTE["surface"], highlightbackground=PALETTE["border"],
                     highlightthickness=1, padx=17, pady=15)
        self.label(c, title.upper(), 9, "gold", "bold").pack(anchor="w")
        self.label(c, main, 17, "white", font=SERIF).pack(anchor="w", pady=(9, 3))
        self.label(c, detail, 9, "muted", justify="left", wraplength=220).pack(anchor="w")
        return c

    def _page_home(self):
        self._eyebrow("Windows native build  /  Installation overview")
        hero = tk.Canvas(self.content, bg=PALETTE["night"], height=323,
                         bd=0, highlightthickness=1, highlightbackground=PALETTE["border"])
        hero.pack(fill="x")
        banner_path = core.LAUNCHER_DIR / "assets" / "tls_field_banner.png"
        try:
            self.hero_image = tk.PhotoImage(file=str(banner_path))
            hero.create_image(0, 0, image=self.hero_image, anchor="nw")
        except tk.TclError:
            # Safe offline fallback for installations without the optional art asset.
            hero.create_rectangle(0, 0, 1600, 340, fill=PALETTE["sidebar"], outline="")
        hero.create_rectangle(30, 45, 35, 244, fill=PALETTE["red"], outline="")
        hero.create_text(53, 46, anchor="nw", text="THE LAST", font=(SERIF, 37),
                         fill=PALETTE["white"])
        hero.create_text(53, 91, anchor="nw", text="STORY", font=(SERIF, 62),
                         fill=PALETTE["white"])
        hero.create_text(55, 196, anchor="nw", text="A NATIVE PC RECOMPILATION", font=(FONT, 11, "bold"),
                         fill=PALETTE["gold"])
        hero.create_text(55, 220, anchor="nw", text="Original Wii game data required.",
                         font=(FONT, 12), fill="#DFDDD5")
        hero.create_line(56, 273, 360, 273, fill=PALETTE["faint"], width=1)
        hero.create_text(56, 289, anchor="nw", text="NTSC-U   ·   " + self.vars["graphics_api"].get().upper() + "   ·   30 FPS",
                         font=(FONT, 10, "bold"), fill="#BECACB")
        self.label(self.content, "THE INSTALLATION", 10, "gold", "bold", bg="bg").pack(anchor="w", pady=(20, 10))
        cards = tk.Frame(self.content, bg=PALETTE["bg"])
        cards.pack(fill="x")
        graphics = "MSAA " + self.vars["msaa_samples"].get() + "  /  FOG " + self.vars["fog_quality"].get().upper()
        c1 = self._card(cards, "Game", "SLSEXJ", "Wii NTSC-U  /  Native recompilation")
        c2 = self._card(cards, "Selected API", self.vars["graphics_api"].get(), "Selection is checked before launch")
        c3 = self._card(cards, "Your graphics", graphics, "Adjust effects in Graphics")
        for i, c in enumerate((c1, c2, c3)):
            c.grid(row=0, column=i, sticky="nsew", padx=(0, 11 if i < 2 else 0))
            cards.columnconfigure(i, weight=1, uniform="cards")
        row = tk.Frame(self.content, bg=PALETTE["bg"])
        row.pack(fill="x", pady=(13, 0))
        self._button(row, "SAVE FILES", self._open_selected_saves, pady=8).pack(side="left", padx=(0, 9))
        self._button(row, "LATEST LOG", self._open_log, pady=8).pack(side="left", padx=(0, 9))
        self._button(row, "GAME DIRECTORY", lambda: self._open_folder(core.PROJECT), pady=8).pack(side="left")

    def _page_display(self):
        self._eyebrow("Resolution and presentation")
        outer, inner = self._panel(); outer.pack(fill="x")
        self._panel_heading(inner, "Display configuration", "Choose how the game is displayed. Window size and internal render scale are separate settings.")
        self._setting(inner, "Window resolution", "The output window size", "resolution", core.RESOLUTIONS, editable=True)
        self._setting(inner, "Internal resolution", "Higher scales improve geometry and edge clarity", "scale", ["Auto", "1x", "2x", "3x", "4x", "5x", "6x"])
        self._setting(inner, "Aspect ratio", "Widescreen 16:9 or the original 4:3 composition", "aspect", ["16:9", "4:3"])
        self._checkrow(inner, "fullscreen", "Launch in fullscreen", "Press F11 while playing to toggle fullscreen.")
        self._footnote("Display options are passed to the existing wiikit runtime. No game logic or saved data is modified.")

    def _compact_setting(self, parent, title, note, key, choices):
        row = tk.Frame(parent, bg=PALETTE["surface"])
        row.pack(fill="x", pady=(8, 12))
        head = tk.Frame(row, bg=PALETTE["surface"])
        head.pack(fill="x")
        self.label(head, title, 10, "white", "bold").pack(side="left", anchor="w")
        combo = ttk.Combobox(head, textvariable=self.vars[key], values=choices,
                             state="readonly", style="TLS.TCombobox", width=28 if key == "ssao_mode" else 14)
        combo.pack(side="right", padx=(6, 0))
        self.label(row, note, 9, "muted", wraplength=390, justify="left").pack(anchor="w", pady=(5, 0))
        tk.Frame(parent, bg=PALETTE["border"], height=1).pack(fill="x")

    def _page_graphics(self):
        self._eyebrow("Graphics settings")
        api_outer, api_panel = self._panel(self.content, padding=19)
        api_outer.pack(fill="x", pady=(0, 12))
        self._panel_heading(api_panel, "Graphics API", "OpenGL uses the original build. Vulkan is experimental and uses separate saves.")
        self._compact_setting(api_panel, "Graphics API", "One shared settings system; native backend selected at launch",
                              "graphics_api", list(graphics_launch.APIS))
        cols = tk.Frame(self.content, bg=PALETTE["bg"])
        cols.pack(fill="x")
        cols.columnconfigure(0, weight=1, uniform="render", minsize=310)
        cols.columnconfigure(1, weight=1, uniform="render", minsize=310)

        left_outer, left = self._panel(cols, padding=19)
        left_outer.grid(row=0, column=0, sticky="nsew", padx=(0, 7))
        self._panel_heading(left, "I.  Image quality", "Texture sampling and edge treatment.")
        self._compact_setting(left, "Texture filtering", "Original / bilinear / trilinear sampling",
                              "texture_filter", ["Original", "Bilinear", "Trilinear"])
        self._compact_setting(left, "Anisotropic filtering", "Clarity on angled surfaces",
                              "anisotropy", ["Off", "2x", "4x", "8x", "16x"])
        self._compact_setting(left, "Post-process AA", "OpenGL: use MSAA. Vulkan: FXAA/SMAA or CAS/FSR, not both",
                              "antialiasing", ["Off", "FXAA", "SMAA 1x High"])
        self._compact_setting(left, "Hardware MSAA", "EFB multisampling; 8x depends on GPU support",
                              "msaa_samples", ["Off", "2x", "4x", "8x"])
        self._compact_setting(left, "SSAO", "Screen-space ambient occlusion and scene-mask debugging.",
                              "ssao_mode", list(SSAO_MODES))

        right_outer, right = self._panel(cols, padding=19)
        right_outer.grid(row=0, column=1, sticky="nsew", padx=(7, 0))
        self._panel_heading(right, "II.  Wii effects", "Keep the game's original art direction.")
        self._compact_setting(right, "Enhanced fog", "Original / smooth blending / subtle gradient dithering",
                              "fog_quality", ["Original", "High", "Ultra"])
        self._compact_setting(right, "Enhanced depth of field", "Improve background blur; preserve sharp portraits and dialogue",
                              "dof_quality", ["Original", "High"])
        self._compact_setting(right, "Bloom", "The game's own additive glow, enhanced",
                              "bloom_mode", ["Wii Original", "Enhanced High", "Enhanced Ultra"])
        self._checkrow(right, "self_shadow_enabled", "Character self-shadows",
                       "Grouped character shadowing; F6 toggles and F5 adjusts strength.")
        self.label(right, "BLOOM INTENSITY   /   0–200%", 9, "gold", "bold").pack(anchor="w", pady=(10, 0))
        self.bloom_scale = tk.Scale(right, from_=0, to=200, resolution=5, orient="horizontal",
            variable=self.vars["bloom_intensity"], bg=PALETTE["surface"], fg=PALETTE["white"],
            troughcolor=PALETTE["surface2"], activebackground=PALETTE["gold"],
            highlightthickness=0, showvalue=True, bd=0)
        self.bloom_scale.pack(fill="x")
        def _toggle_bloom_intensity(*_):
            self.bloom_scale.configure(state="normal" if self.vars["bloom_mode"].get() != "Wii Original" else "disabled")
        self.vars["bloom_mode"].trace_add("write", _toggle_bloom_intensity)
        _toggle_bloom_intensity()

        presentation_outer, presentation = self._panel(self.content, padding=19)
        presentation_outer.pack(fill="x", pady=(16, 0))
        self._panel_heading(presentation, "III.  Presentation", "Enhanced presentation is always active. CAS and FSR 1 remain optional.")
        self._checkrow(presentation, "cas_enabled", "AMD FidelityFX CAS sharpening",
                       "Optional final-image sharpening; enhanced presentation is always on.")
        strength = tk.Frame(presentation, bg=PALETTE["surface"])
        strength.pack(fill="x", pady=(4, 9))
        self.label(strength, "CAS STRENGTH", 9, "gold", "bold").pack(side="left", padx=(0, 15))
        tk.Scale(strength, from_=0, to=100, orient="horizontal", resolution=1,
                 variable=self.vars["cas_strength"], bg=PALETTE["surface"], fg=PALETTE["white"],
                 troughcolor=PALETTE["surface2"], highlightthickness=0, bd=0,
                 activebackground=PALETTE["gold"], length=250).pack(side="left", fill="x", expand=True)
        self._setting(presentation, "AMD FSR 1 upscaling", "Post-presentation scaling; does not lower Wii EFB resolution",
                      "fsr1_mode", ["Off", "Ultra Quality", "Quality", "Balanced", "Performance"])
        sharp = tk.Frame(presentation, bg=PALETTE["surface"])
        sharp.pack(fill="x", pady=(7, 3))
        self.label(sharp, "FSR 1 RCAS", 9, "gold", "bold").pack(side="left", padx=(0, 15))
        tk.Scale(sharp, from_=0, to=100, orient="horizontal", resolution=1,
                 variable=self.vars["fsr1_sharpness"], bg=PALETTE["surface"], fg=PALETTE["white"],
                 troughcolor=PALETTE["surface2"], highlightthickness=0, bd=0,
                 activebackground=PALETTE["gold"], length=250).pack(side="left", fill="x", expand=True)

        note = tk.Frame(self.content, bg=PALETTE["sidebar"], padx=19, pady=16,
                        highlightbackground=PALETTE["border"], highlightthickness=1)
        note.pack(fill="x", pady=(14, 0))
        self.label(note, "FOG IS A RENDERER OPTION", 10, "gold", "bold", bg="sidebar").pack(anchor="w")
        self.label(note,
                   "Original is the default. High and Ultra require the installed GX Fog v1 renderer; "
                   "the launcher checks the executable before starting the game. "
                   "Changing fog quality may rebuild shaders on the next launch.",
                   10, "muted", bg="sidebar", justify="left", wraplength=840).pack(anchor="w", pady=(6, 0))
        self._footnote("Vulkan is not release-validated. OpenGL remains the original build; no automatic fallback.")

    def _page_audio(self):
        # TLS-AUDIO-V085: settings supported by the optional native audio build.
        self._eyebrow("Sound and output")
        outer, inner = self._panel(); outer.pack(fill="x")
        self._panel_heading(inner, "Audio Studio", "Choose a playback device and adjust game-wide audio before launching.")
        self._checkrow(inner, "audio", "Enable game audio", "Keep enabled for normal gameplay; Disable is for diagnostic use.")
        self._checkrow(inner, "audio_mute", "Mute without disabling the audio engine", "Silences playback without altering the game's audio processing.")
        self.label(inner, "MASTER VOLUME", 10, "gold", "bold").pack(anchor="w", pady=(12, 2))
        scale_row = tk.Frame(inner, bg=PALETTE["surface"]); scale_row.pack(fill="x")
        scale = tk.Scale(scale_row, from_=0, to=100, resolution=1, orient="horizontal",
                         variable=self.vars["master_volume"], bg=PALETTE["surface"],
                         fg=PALETTE["white"], troughcolor=PALETTE["surface2"],
                         activebackground=PALETTE["gold"], highlightthickness=0,
                         showvalue=True, length=500, bd=0)
        scale.pack(side="left", fill="x", expand=True)
        tk.Frame(inner, bg=PALETTE["border"], height=1).pack(fill="x", pady=(12, 14))
        self.label(inner, "AUDIO OUTPUT", 10, "gold", "bold").pack(anchor="w")
        self.label(inner, "Select a connected playback device, or leave System Default for Windows routing.",
                   9, "muted", wraplength=690, justify="left").pack(anchor="w", pady=(4, 7))
        device_row = tk.Frame(inner, bg=PALETTE["surface"]); device_row.pack(fill="x")
        self.audio_device_combo = ttk.Combobox(device_row, textvariable=self.vars["audio_device"],
                   state="readonly", style="TLS.TCombobox", width=40)
        self.audio_device_combo.pack(side="left", fill="x", expand=True, padx=(0, 12))
        self._button(device_row, "REFRESH DEVICES", self._refresh_audio_devices, pady=8).pack(side="left")
        self.audio_device_status = self.label(inner, "", 9, "muted", wraplength=680, justify="left")
        self.audio_device_status.pack(anchor="w", pady=(7, 9))
        self._checkrow(inner, "audio_debug", "Audio diagnostics in runtime log", "Reports buffering and underruns for troubleshooting.")
        row = tk.Frame(inner, bg=PALETTE["surface"]); row.pack(fill="x", pady=(8, 0))
        self._button(row, "WINDOWS VOLUME MIXER", lambda: self._system_page("ms-settings:apps-volume"), pady=7).pack(side="left", padx=(0, 10))
        self._button(row, "SOUND SETTINGS", lambda: self._system_page("ms-settings:sound"), pady=7).pack(side="left")
        self._refresh_audio_devices()
        if not core.has_audio_studio_runtime():
            self._footnote("Audio Studio native runtime is not yet verified. Master volume, mute, and device selection need Build-AudioStudio to work in-game. The existing sound toggle remains usable.")
        else:
            self._footnote("Settings apply when the game next launches. Music, voice, and effects cannot yet be adjusted separately.")

    def _refresh_audio_devices(self):
        # Enumerate via the same SDL3 DLL used by the runtime; never assume a device exists.
        try:
            from tls_audio_devices import playback_device_names
            binpath = core.find_sdl_bin()
            names = playback_device_names(binpath / "SDL3.dll" if binpath else None)
            selected = self.vars["audio_device"].get()
            options = ["System Default"] + [n for n in names if n != "System Default"]
            if selected not in options:
                options.append(selected)  # Preserve choice; runtime will fall back safely.
                status = "Previously selected device is unavailable. The game will use Windows default."
            else:
                status = f"{len(names)} playback device(s) detected."
            self.audio_device_combo.configure(values=options)
            self.audio_device_status.configure(text=status)
        except Exception as exc:
            selected = self.vars["audio_device"].get()
            self.audio_device_combo.configure(values=list(dict.fromkeys(["System Default", selected])))
            self.audio_device_status.configure(text=f"Unable to list devices: {exc}. Windows default remains available.")

    def _page_controls(self):
        # Gamepad artwork/remapping from Controller Studio v0.8.3 remains unchanged.
        # Keyboard editing writes only the [Classic Controller] mappings in keys.txt.
        tabs = ttk.Notebook(self.content, style="TLSInput.TNotebook")
        tabs.pack(fill="both", expand=True)
        gamepad_tab = tk.Frame(tabs, bg=PALETTE["bg"])
        keyboard_tab = tk.Frame(tabs, bg=PALETTE["bg"])
        tabs.add(gamepad_tab, text="  GAMEPADS  ")
        tabs.add(keyboard_tab, text="  KEYBOARD + MOUSE  ")
        self.controller_panel = studio.ControllerPanel(
            gamepad_tab, self.pad_profiles, self.pad_probe, changed=self._mark_dirty)
        self.controller_panel.pack(fill="both", expand=True, pady=(10, 0))
        self.keyboard_panel = kb.KeyboardPanel(
            keyboard_tab, keys_path=core.KEYS, defaults=core.DEFAULT_KEYS,
            backup_dir=core.BACKUPS, input_var=self.vars["input"],
            sdl_dll=(core.find_sdl_bin() / "SDL3.dll" if core.find_sdl_bin() else None))
        self.keyboard_panel.pack(fill="both", expand=True, pady=(10, 0))

    def _page_advanced(self):
        self._eyebrow("Runtime and troubleshooting")
        outer, inner=self._panel(); outer.pack(fill="x")
        self._panel_heading(inner,"System options", "For compatibility testing, keep the default settings unless diagnosing a specific issue.")
        self._setting(inner,"Frames ahead","Controls frame queue depth, not the frame-rate limit", "frames_ahead", ["1", "2", "3"])
        self._setting(inner,"System language","Emulated console's region language", "language", list(core.LANGUAGES))
        # TLS_SHADER_FAST_V1: replace the old checkbox, overridden by _play().
        prep_row = tk.Frame(inner, bg=PALETTE["surface"])
        prep_row.pack(fill="x", pady=(9, 5))
        tk.Label(prep_row, text="Shader preparation", bg=PALETTE["surface"],
                 fg=PALETTE["white"], font=(FONT, 10)).pack(side="left", padx=(0, 14))
        ttk.Combobox(prep_row, textvariable=self.shader_prep_mode, state="readonly",
                     style="TLS.TCombobox", width=30,
                     values=("Full (existing smoothness)", "Balanced (1024 shaders)",
                             "Fast (512 shaders)")).pack(side="left")
        self._checkrow(inner,"perf","Enable runtime performance logging","Adds WIIKIT_PERF=1 to the game environment.")
        row=tk.Frame(self.content,bg=PALETTE["bg"]); row.pack(fill="x",pady=(17,0))
        self._button(row,"RESTORE DEFAULT SETTINGS",self._reset,pady=10).pack(side="left",padx=(0,10))
        self._button(row,"VIEW LOGS",lambda:self._open_folder(core.LOGS),pady=10).pack(side="left",padx=(0,10))
        self._button(row,"RUNTIME STATUS",self._show_runtime_status,pady=10).pack(side="left")
        self._footnote("This launcher never recompiles or replaces wiiboot.exe. Game data, NAND saves and shader cache stay inside this installation.")

    def _page_diagnostics(self):
        self._eyebrow("Runtime diagnostics v1.1")
        outer, inner = self._panel(); outer.pack(fill="x")
        self._panel_heading(inner, "Diagnostic recording", "Records system load and the existing wiiboot output without patching the game executable.")
        row = tk.Frame(inner, bg=PALETTE["surface"]); row.pack(fill="x", pady=10)
        self.label(row, "SAMPLING MODE", 10, "muted", "bold").pack(side="left", padx=(0, 20))
        for mode in ("Off", "Normal", "Detailed"):
            tk.Radiobutton(row, text=mode, variable=self.diag_mode, value=mode,
                           bg=PALETTE["surface"], fg=PALETTE["white"],
                           activebackground=PALETTE["surface"],
                           activeforeground=PALETTE["white"],
                           selectcolor=PALETTE["surface2"],
                           font=(FONT, 10)).pack(side="left", padx=(0, 13))
        self._footnote("Detailed samples about every 2–3 seconds; Normal samples about every 10–11 seconds. "
                       "Install optional psutil to collect CPU/RAM usage: py -m pip install psutil. "
                       "Sampling mode applies to the NEXT launch. The game log is still recorded in every mode.")
        row = tk.Frame(self.content, bg=PALETTE["bg"]); row.pack(fill="x", pady=(18, 10))
        self._button(row, "MARK GAME EVENT", self._diag_mark, pady=10).pack(side="left", padx=(0, 8))
        self._button(row, "EXPORT SESSION ZIP", self._diag_export, pady=10).pack(side="left", padx=(0, 8))
        row2 = tk.Frame(self.content, bg=PALETTE["bg"]); row2.pack(fill="x")
        self._button(row2, "OPEN DIAGNOSTICS", lambda: self._open_folder(core.LOGS / "diagnostics"), pady=10).pack(side="left", padx=(0, 8))
        self._button(row2, "OPEN GAME LOG", self._open_log, pady=10).pack(side="left")
        session = self.diag_session
        state = (f"Current session: {session.folder.name}" if session else
                 "No diagnostic session launched in this launcher window yet.")
        self.label(self.content, state, 11, "gold", bg="bg", wraplength=700,
                   justify="left").pack(anchor="w", pady=(20, 8))
        self._footnote("An event marker records the time of a problem, not its internal cause. "
                       "A frozen game may still render; the logger cannot identify individual Wii script states. "
                       "If you close the launcher during play, telemetry stops but the game continues running.")

    def _diag_mark(self):
        session = self.diag_session
        if not session:
            messagebox.showinfo("Diagnostics", "Start the game from this launcher first.", parent=self)
            return
        note = simpledialog.askstring("Mark game event", "What happened? (cutscene, freeze, chapter, etc.)", parent=self)
        if note:
            try:
                session.mark(note)
                messagebox.showinfo("Event marked", "Timestamp added to events.log.", parent=self)
            except OSError as exc:
                messagebox.showerror("Marker failed", str(exc), parent=self)

    def _diag_export(self):
        session = self.diag_session
        if not session:
            messagebox.showinfo("Diagnostics", "No diagnostic session to export yet.", parent=self)
            return
        try:
            result = session.export()
            messagebox.showinfo("Session exported", f"Created:\n{result}\n\nCheck the ZIP before sharing; logs can contain local paths.", parent=self)
        except (OSError, ValueError) as exc:
            messagebox.showerror("Export failed", str(exc), parent=self)

    def _show_runtime_status(self):
        """Read-only report of features compiled into this specific wiiboot build."""
        try:
            runtime = graphics_launch.resolve_runtime(core.PROJECT, self.vars["graphics_api"].get())
            report = bloom_features.detect(runtime.executable, core.ROOT)
            names = {
                'texture_filters': 'Texture / anisotropic filtering',
                'fxaa': 'FXAA',
                'smaa': 'SMAA 1x High',
                'controller_remap': 'Native controller remapping',
                'audio_studio': 'Audio Studio',
            }
            lines = [f"Launcher v{self.release_version} — {runtime.api} runtime features", str(runtime.executable), ""]
            for key, title in names.items():
                enabled = report['features'].get(key, False)
                evidence = report['evidence'].get(key, 'not verified')
                lines.append(f"{'VERIFIED' if enabled else 'NOT VERIFIED'}  {title}")
                lines.append(f"    {evidence}")
            if report.get('warning'):
                lines.extend(["", f"Probe notice: {report['warning']}"])
            lines.extend(["", "Checks confirm known build signatures, not full-game compatibility."])
            messagebox.showinfo("Runtime feature status", "\n".join(lines), parent=self)
        except (OSError, ValueError) as exc:
            messagebox.showerror("Runtime status unavailable", str(exc), parent=self)

    def _footnote(self, text):
        self.label(self.content,text,10,"dim",bg="bg",wraplength=760,justify="left").pack(anchor="w",pady=(16,0))

    def _write_renderer_extras(self):
        # Saved separately to preserve the existing core settings schema.
        payload = {"self_shadow_enabled": bool(self.vars["self_shadow_enabled"].get()),
                   "msaa_samples": {"Off": 1, "2x": 2, "4x": 4, "8x": 8}[self.vars["msaa_samples"].get()],
                   "ssao_mode": self.vars["ssao_mode"].get(),
                   "fog_quality": self.vars["fog_quality"].get(),
                   "dof_quality": self.vars["dof_quality"].get()}
        dest = self._renderer_extras_file
        temp = dest.with_suffix(".json.tmp")
        temp.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
        os.replace(temp, dest)

    @staticmethod
    def _dof_runtime_ready(executable):
        try:
            with open(executable, "rb") as stream:
                carry = b""
                while True:
                    part = stream.read(1024 * 1024)
                    if not part:
                        return False
                    data = carry + part
                    if b"TLS_DOF_HIGH_V1 APPLIED" in data:
                        return True
                    carry = data[-64:]
        except OSError:
            return False

    @staticmethod
    def _fog_runtime_ready(executable):
        marker = b"TLS_GX_FOG_V1 selected="
        try:
            with open(executable, "rb") as stream:
                tail = b""
                while True:
                    chunk = stream.read(1024 * 1024)
                    if not chunk:
                        break
                    if marker in tail + chunk:
                        return True
                    tail = chunk[-len(marker):]
        except OSError:
            return False
        return False

    def _current(self):
        s={k:v.get() for k,v in self.vars.items() if k not in ("bloom_mode","bloom_intensity","self_shadow_enabled","msaa_samples","fog_quality","dof_quality","ssao_mode")}
        # Always use enhanced presentation from the GUI, regardless of old saved settings.
        s["postprocess_test"] = True
        core.validate_settings(s)
        return s

    def _save(self):
        try:
            s=self._current()
            core.write_settings(s)
            bloom={"mode":self.vars["bloom_mode"].get(),"intensity":int(self.vars["bloom_intensity"].get())}
            self._bloom_file.write_text(json.dumps(bloom,indent=2)+"\n",encoding="utf-8")
            self._write_renderer_extras()
            self._shader_prep_file.write_text(self.shader_prep_mode.get() + "\n", encoding="utf-8")
            self.pad_profiles.save()
            self.settings=s
            self.dirty=False
            self.save_status.configure(text="SETTINGS SAVED LOCALLY",fg=PALETTE["green"])
            if self.current_page=="home":
                self._show("home")
            return True
        except (OSError,ValueError) as exc:
            messagebox.showerror("Unable to save settings",str(exc),parent=self)
            return False

    def _reset(self):
        if not messagebox.askyesno("Restore settings", "Restore default options? Game saves will not be affected.",parent=self):
            return
        for k,v in core.DEFAULT.items():
            self.vars[k].set(v)
        self.vars["bloom_mode"].set("Wii Original")
        self.vars["bloom_intensity"].set(100)
        self.vars["self_shadow_enabled"].set(False)
        self.vars["msaa_samples"].set("Off")
        self.vars["ssao_mode"].set("Off")
        self.vars["fog_quality"].set("Original")
        self.vars["dof_quality"].set("Original")
        self._save()
        self._show(self.current_page)

    def _edit_keys(self):
        try:
            if not core.KEYS.exists():
                core.KEYS.parent.mkdir(parents=True,exist_ok=True)
                core.KEYS.write_text(core.DEFAULT_KEYS,encoding="utf-8")
            if sys.platform=="win32":
                subprocess.Popen(["notepad.exe",str(core.KEYS)])
            else:
                messagebox.showinfo("Keyboard bindings",f"Open {core.KEYS}",parent=self)
        except OSError as exc:
            messagebox.showerror("Can't open bindings",str(exc),parent=self)

    def _open_folder(self,p):
        try:
            p.mkdir(parents=True,exist_ok=True)
            if sys.platform=="win32":
                os.startfile(str(p))
            else:
                messagebox.showinfo("Folder",str(p),parent=self)
        except OSError as exc:
            messagebox.showerror("Cannot open folder",str(exc),parent=self)

    def _system_page(self,uri):
        try:
            if sys.platform=="win32":
                os.startfile(uri)
            else:
                messagebox.showinfo("Windows settings",uri,parent=self)
        except OSError as exc:
            messagebox.showerror("Cannot open settings",str(exc),parent=self)

    def _open_log(self):
        p=self.last_log
        if not p:
            candidates=sorted(core.LOGS.glob("launcher-*.log"),reverse=True) if core.LOGS.exists() else []
            if candidates: p=candidates[0]
        if not p or not p.exists():
            messagebox.showinfo("Session logs","No launcher session log is available yet.",parent=self)
            return
        if sys.platform=="win32":
            subprocess.Popen(["notepad.exe",str(p)])
        else:
            messagebox.showinfo("Session log",str(p),parent=self)

    def _refresh(self):
        missing,sdl=core.check_required()
        if not sdl:
            missing.append("Local SDL3.dll")
        if missing:
            self.status.configure(text=f"Installation needs attention • {len(missing)} missing item(s)",fg=PALETTE["bad"])
        elif self.proc is None:
            self.status.configure(text="READY  •  GAME FILES AND SDL3 DETECTED",fg=PALETTE["green"])
        if self.proc is not None:
            code=self.proc.poll()
            if self.diag_session is not None:
                try: self.diag_session.sample(code is None)
                except OSError: pass
            if code is not None:
                if self.diag_session is not None:
                    try: self.diag_session.finish(code)
                    except OSError: pass
                self.proc=None
                self.play_button.configure(state="normal",text="▶  BEGIN / CONTINUE")
                self.status.configure(text=f"GAME CLOSED  •  EXIT CODE {code}", fg=PALETTE["gold"] if code else PALETTE["green"])
        self._refresh_job=self.after(1500,self._refresh)

    def _open_selected_saves(self):
        try:
            runtime = graphics_launch.resolve_runtime(core.PROJECT, self.vars["graphics_api"].get())
            self._open_folder(runtime.nand or core.NAND)
        except (OSError, ValueError) as exc:
            messagebox.showerror("Save folder unavailable", str(exc), parent=self)

    def _play(self):
        if self.proc is not None: return
        if (core.ROOT / "DEVELOPMENT-HOLD.txt").is_file() or (core.LAUNCHER_DIR / "INCOMPLETE-INTEGRATION.txt").is_file():
            messagebox.showerror("Development hold", "This checkpoint is not cleared for installation or launch.", parent=self)
            return
        missing,sdl=core.check_required()
        if not sdl: missing.append("SDL3.dll (64-bit MinGW)")
        if missing:
            messagebox.showerror("Missing runtime files","Missing files:\n\n"+"\n".join(missing),parent=self)
            return
        try:
            s=self._current()
            runtime = graphics_launch.resolve_runtime(core.PROJECT, s["graphics_api"])
            graphics_launch.validate_presentation(runtime.api, s)
            features = bloom_features.detect(runtime.executable, core.ROOT)["features"]
            # TLS-PRECACHE-ALWAYS-V1-1: always include the shader list.
            s["preload"] = True
            # Auto-detection should work even when the Controls tab was never opened.
            if self.pad_probe.dll:
                self.pad_probe.poll()
            family=self.pad_profiles.effective_family(self.pad_probe.family)
            mapping=self.pad_profiles.mappings[family]
            remap_available=features.get("controller_remap", False)
            if not remap_available and mapping != studio.DEFAULT_MAP[family]:
                raise ValueError("Custom controller remapping requires the optional Controls Runtime v0.6 patch. Run Build-ControlsRuntime.ps1 first, or restore the recommended controller mapping.")
            # Stock wiikit supports Position/Label only, which suits our
            # recommended Nintendo versus Xbox/PlayStation mappings.
            s["face_buttons"]="Position" if family=="Nintendo" else "Label"
            core.write_settings(s)
            self._write_renderer_extras()
            self.pad_profiles.save()
            self.settings=s
            core.update_keys(s)
            active_nand = runtime.nand or core.NAND
            for p in (core.LOGS,runtime.working_directory,active_nand,core.TEMP): p.mkdir(parents=True,exist_ok=True)
            env=os.environ.copy()
            graphics_launch.apply_backend_environment(env, runtime)
            # Optional native renderer controls. Clear inherited test-script
            # switches when OFF, so the GUI settings are authoritative.
            env.pop("TLS_SELF_SHADOW_V1", None)
            env.pop("TLS_MSAA_SAMPLES", None)
            # Menu selection always overrides inherited developer/test settings.
            fog_quality = self.vars["fog_quality"].get()
            if fog_quality not in ("Original", "High", "Ultra"):
                raise ValueError("Unknown fog quality; select Original, High or Ultra.")
            env["TLS_FOG_QUALITY"] = fog_quality
            dof_quality = self.vars["dof_quality"].get()
            if dof_quality not in ("Original", "High"):
                raise ValueError("Unknown DoF quality; select Original or High.")
            env["TLS_DOF_QUALITY"] = dof_quality
            if self.vars["self_shadow_enabled"].get():
                env["TLS_SELF_SHADOW_V1"] = "1"
                env.pop("TLS_SHADOW_EDGE", None)  # avoid old shadow-blur experiment
            msaa_choice = self.vars["msaa_samples"].get()
            if msaa_choice not in ("Off", "2x", "4x", "8x"):
                raise ValueError("Unknown MSAA mode; select Off, 2x, 4x or 8x.")
            if msaa_choice != "Off":
                env["TLS_MSAA_SAMPLES"] = msaa_choice[:-1]
            # Never inherit a developer preview setting when the GUI is Off.
            env["TLS_SSAO_MODE"] = SSAO_MODES[normalize_ssao_label(self.vars["ssao_mode"].get())]
            # TLS-PRECACHE-ALWAYS-V1-1: load validated GPU programs before gameplay.
            env["TLS_SHADER_PRECACHE_BLOCKING"] = "1"
            # TLS_SHADER_FAST_V1: no worker GL context, no shader-cache deletion.
            selected = self.shader_prep_mode.get()
            budget = {"Balanced (1024 shaders)": "1024", "Fast (512 shaders)": "512"}.get(selected)
            if budget:
                env["TLS_SHADER_PRECACHE_LIMIT"] = budget
            else:
                env.pop("TLS_SHADER_PRECACHE_LIMIT", None)
            self._shader_prep_file.write_text(selected + "\n", encoding="utf-8")
            env["PATH"]=str(sdl)+os.pathsep+env.get("PATH","")
            env["TEMP"]=env["TMP"]=str(core.TEMP)
            if not features.get("audio_studio", False) and (
                    str(s["master_volume"]) != "100" or s["audio_mute"] or
                    s["audio_device"] != "System Default"):
                raise ValueError("Master volume and device selection require the matching Audio Studio runtime. Run Build-AudioStudio.cmd or use defaults.")
            if features.get("audio_studio", False):
                env["TLS_MASTER_VOLUME"] = "0" if s["audio_mute"] else str(int(s["master_volume"]))
                if s["audio_device"] != "System Default":
                    env["TLS_AUDIO_DEVICE"] = s["audio_device"]
                else:
                    env.pop("TLS_AUDIO_DEVICE", None)
            else:
                env.pop("TLS_MASTER_VOLUME", None)
                env.pop("TLS_AUDIO_DEVICE", None)
            if s["audio_debug"]: env["WIIKIT_AUDIODBG"] = "1"
            else: env.pop("WIIKIT_AUDIODBG", None)

            if (s["texture_filter"]!="Original" or s["anisotropy"]!="Off") and not features.get("texture_filters", False):
                raise ValueError("Texture enhancements require a verified compatible renderer build. Select Original / Off, or verify the Graphics Phase 1 patch and its compatibility marker.")
            env["TLS_TEXTURE_FILTER"]=s["texture_filter"].lower()
            env["TLS_ANISOTROPY"]=s["anisotropy"].replace("x","") if s["anisotropy"]!="Off" else "1"
            if s["antialiasing"]=="FXAA" and not features.get("fxaa", False):
                raise ValueError("FXAA is not verified for this executable. Select Off or install a matching FXAA build.")
            if s["antialiasing"]=="SMAA 1x High" and not features.get("smaa", False):
                raise ValueError("SMAA 1x High is not verified for this executable. Select Off or install a matching SMAA build.")
            env["TLS_FXAA"]="1" if s["antialiasing"]=="FXAA" else "0"
            env["TLS_SMAA"]="1" if s["antialiasing"]=="SMAA 1x High" else "0"
            if not features.get("postprocess_staging", False):
                raise ValueError("Enhanced presentation is required by this launcher, but the compiled wiiboot.exe does not contain its runtime. The game was not launched.")
            if s["cas_enabled"] and not features.get("cas", False):
                raise ValueError("CAS requires the matching compiled CAS runtime. Build wiiboot.exe with the CAS patch or disable CAS.")
            env["TLS_POSTPROCESS_TEST"] = "1"  # Always on in the GUI. Manual launches may still use the legacy path.
            env["TLS_CAS"] = "1" if s["cas_enabled"] else "0"
            env["TLS_CAS_STRENGTH"] = str(int(s["cas_strength"]))
            if s["fsr1_mode"] != "Off" and not features.get("fsr1", False):
                raise ValueError("FSR 1 needs the matching rebuilt runtime. Build wiiboot.exe first.")
            env["TLS_FSR1_MODE"] = s["fsr1_mode"]
            env["TLS_FSR1_SHARPNESS"] = str(int(s["fsr1_sharpness"]))
            bloom_mode=self.vars["bloom_mode"].get()
            if bloom_mode!="Wii Original" and not features.get("bloom", False):
                raise ValueError("Enhanced Bloom requires the matching compiled renderer. Rebuild wiiboot.exe or select Wii Original.")
            env["TLS_BLOOM_MODE"]={"Wii Original":"Original","Enhanced High":"High","Enhanced Ultra":"Ultra"}[bloom_mode]
            env["TLS_BLOOM_INTENSITY"]=str(int(self.vars["bloom_intensity"].get()))
            if remap_available:
                env["TLS_PADMAP"]=studio.serialize_padmap(mapping)
            else:
                env.pop("TLS_PADMAP",None)
            if s["perf"]: env["WIIKIT_PERF"]="1"
            else: env.pop("WIIKIT_PERF",None)
            # TLS-INTEGRATED-NAND-BACKUP-V1
            backup_path = tls_nand_backup.backup(active_nand, core.ROOT / "backups" / ("auto-nand-vulkan-r2" if runtime.nand else "auto-nand"))
            print(f"Verified NAND backup: {backup_path}")
            args=graphics_launch.route_command(core.make_cmd(s), s, runtime)
            if fog_quality != "Original" and not self._fog_runtime_ready(args[0]):
                raise ValueError(
                    "Enhanced fog was selected, but the current wiiboot.exe does not contain "
                    "the GX Fog v1 renderer. Install TLS_GX_Fog_Enhanced_v1 first, "
                    "or choose Original fog. The game was not launched.")
            if dof_quality == "High" and not self._dof_runtime_ready(args[0]):
                raise ValueError("Enhanced DoF is selected, but the current wiiboot.exe does not contain the DoF High v1 renderer. Choose Original or install the matching DoF package.")
            if self.diag_mode.get() != "Off":
                args.extend(["--watch", "10" if self.diag_mode.get() == "Detailed" else "30"])
                if self.diag_mode.get() == "Detailed":
                    env["WIIKIT_TLS_DIAG"] = "1"
                else:
                    env.pop("WIIKIT_TLS_DIAG", None)
            else:
                env.pop("WIIKIT_TLS_DIAG", None)
            stamp=dt.datetime.now().strftime("%Y%m%d-%H%M%S-%f")
            self.last_log=core.LOGS/f"launcher-{stamp}.log"
            native_logs = None
            if runtime.api == "Vulkan":
                native_logs = core.LOGS / ("vulkan-validation-" + stamp)
                graphics_launch.apply_validation_diagnostics(env, runtime, native_logs)
            flags=getattr(subprocess,"CREATE_NO_WINDOW",0)
            with self.last_log.open("w",encoding="utf-8") as log:
                log.write(f"The Last Story launcher UI v{self.release_version}\n")
                log.write("Command: "+subprocess.list2cmdline(args)+"\n")
                log.write("Graphics API: " + runtime.api + "\n")
                log.write("Renderer settings: self-shadows=" +
                    ("ON" if self.vars["self_shadow_enabled"].get() else "OFF") +
                    ", MSAA=" + self.vars["msaa_samples"].get() +
                    ", fog=" + fog_quality +
                    ", dof=" + dof_quality + "\n\n")
                log.flush()
                self.proc=subprocess.Popen(args,cwd=str(runtime.working_directory),env=env,
                                            stdin=subprocess.DEVNULL,stdout=log,
                                            stderr=subprocess.STDOUT,creationflags=flags)
            self.diag_session = None
            if self.diag_mode.get() != "Off":
                try:
                    folder = core.LOGS / "diagnostics" / f"session-{stamp}"
                    self.diag_session = diagnostics.Session(folder, self.proc.pid, self.last_log, args, self.diag_mode.get(), native_logs=native_logs)
                except OSError as exc:
                    messagebox.showwarning("Diagnostics unavailable", f"Game launched, but diagnostics could not start: {exc}", parent=self)
            self.dirty=False
            self.save_status.configure(text="SETTINGS SAVED LOCALLY",fg=PALETTE["green"])
            self.play_button.configure(state="disabled",text="GAME RUNNING")
            self.status.configure(text="GAME RUNNING  •  CLOSE THE GAME WINDOW TO RETURN",fg=PALETTE["gold"])
        except (OSError,ValueError,subprocess.SubprocessError) as exc:
            self.proc=None
            messagebox.showerror("Launch failed",str(exc),parent=self)

    def _close(self):
        if self.proc is not None:
            if not messagebox.askyesno("Close launcher?","The game will remain running if you close the launcher. Continue?",parent=self):
                return
        if self.dirty:
            answer=messagebox.askyesnocancel("Unsaved settings","Save your changed settings before closing?",parent=self)
            if answer is None: return
            if answer and not self._save(): return
        if self.diag_session is not None and self.proc is not None:
            try: self.diag_session.detach()
            except OSError: pass
        if self._refresh_job:
            self.after_cancel(self._refresh_job)
        self.pad_probe.close()
        self.destroy()


if __name__=="__main__":
    try:
        PremiumLauncher().mainloop()
    except tk.TclError as exc:
        print("The launcher could not initialize the GUI:",exc,file=sys.stderr)
        sys.exit(1)
