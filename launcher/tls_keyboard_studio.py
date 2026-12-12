"""The Last Story — Keyboard & Mouse Studio v0.8.4.

Edits ONLY the existing wiikit Classic Controller [Classic Controller] bindings in
build/keys.txt. The renderer, executable, NAND, and Wii Remote bindings are untouched.
Uses Tkinter alone. Mouse buttons can be assigned; relative mouse-look is not a
supported runtime feature and is intentionally NOT advertised.
"""
from __future__ import annotations

import ctypes
import datetime as dt
import json
import os
from pathlib import Path
import re
import tkinter as tk
from tkinter import messagebox, simpledialog, ttk

BG = "#10120F"
PANEL = "#20241f"
PANEL2 = "#30362f"
EDGE = "#40473c"
GOLD = "#d4b077"
WHITE = "#ece8dd"
MUTED = "#a6afa1"
GREEN = "#9fbf94"

ACTIONS = (
    "A", "B", "X", "Y", "L", "R", "ZL", "ZR", "Plus", "Minus", "Home",
    "Up", "Down", "Left", "Right",
    "Left Stick Up", "Left Stick Down", "Left Stick Left", "Left Stick Right",
    "Right Stick Up", "Right Stick Down", "Right Stick Left", "Right Stick Right",
)
MOUSE = ("Mouse Left", "Mouse Right", "Mouse Middle", "Mouse X1", "Mouse X2")
RESERVED = {"Escape", "F11", "F12"}

# SDL3 accepts these as SDL_GetScancodeFromName names. Keep aliases out of the
# on-disk profile: the runtime's source uses SDL physical scancodes.
KEY_ROWS = [
    [("1",1),("2",1),("3",1),("4",1),("5",1),("6",1),("7",1),("8",1),("9",1),("0",1),("Backspace",2.1)],
    [("Tab",1.5),*( (k,1) for k in "QWERTYUIOP" ),("Left Bracket",1.3),("Right Bracket",1.3)],
    [("CapsLock",1.8),*( (k,1) for k in "ASDFGHJKL" ),("Semicolon",1.2),("Return",2)],
    [("Left Shift",2.1),*( (k,1) for k in "ZXCVBNM" ),("Comma",1),("Period",1),("Slash",1),("Right Shift",1.6)],
    [("Left Ctrl",1.6),("Left Alt",1.5),("Space",6.2),("Right Alt",1.5),("Up",1),("Down",1),("Left",1),("Right",1)],
]
KEYSYM_MAP = {
    "Return":"Return", "KP_Enter":"Keypad Enter", "BackSpace":"Backspace",
    "Tab":"Tab", "space":"Space", "Shift_L":"Left Shift", "Shift_R":"Right Shift",
    "Control_L":"Left Ctrl", "Control_R":"Right Ctrl", "Alt_L":"Left Alt", "Alt_R":"Right Alt",
    "Left":"Left", "Right":"Right", "Up":"Up", "Down":"Down",
    "minus":"Minus", "equal":"Equals", "bracketleft":"Left Bracket",
    "bracketright":"Right Bracket", "semicolon":"Semicolon", "apostrophe":"Apostrophe",
    "comma":"Comma", "period":"Period", "slash":"Slash", "backslash":"Backslash",
    "grave":"Grave", "Delete":"Delete", "Insert":"Insert", "Home":"Home", "End":"End",
    "Prior":"PageUp", "Next":"PageDown", "Caps_Lock":"CapsLock",
    "KP_0":"Keypad 0", "KP_1":"Keypad 1", "KP_2":"Keypad 2", "KP_3":"Keypad 3",
    "KP_4":"Keypad 4", "KP_5":"Keypad 5", "KP_6":"Keypad 6", "KP_7":"Keypad 7",
    "KP_8":"Keypad 8", "KP_9":"Keypad 9", "KP_Decimal":"Keypad .",
}
KNOWN_KEYS = (set("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") |
              set(KEYSYM_MAP.values()) |
              {f"F{i}" for i in range(1, 25)} |
              {"Keypad +", "Keypad -", "Keypad *", "Keypad /"})


def normalize_key(keysym: str) -> str | None:
    if keysym == "Escape":
        return None
    if len(keysym) == 1 and keysym.isascii() and keysym.isalnum():
        return keysym.upper()
    if re.fullmatch(r"F(?:[1-9]|1[0-9]|2[0-4])", keysym):
        return keysym
    return KEYSYM_MAP.get(keysym)


def parse_classic(text: str, defaults: str) -> dict[str, list[str]]:
    def scan(src):
        found = {}
        classic = False
        for line in src.splitlines():
            striped = line.strip()
            if striped.startswith("[") and "]" in striped:
                classic = striped[1:striped.index("]")].strip().casefold() in ("classic controller", "classic")
                continue
            if classic and "=" in striped and not striped.startswith("#"):
                key, val = (p.strip() for p in striped.split("=", 1))
                action = next((a for a in ACTIONS if a.casefold() == key.casefold()), None)
                if action:
                    found[action] = [x.strip() for x in val.split(",") if x.strip()]
        return found
    base = scan(defaults)
    return {k: list(scan(text).get(k, base.get(k, []))) for k in ACTIONS}


def update_classic_only(text: str, mapping: dict[str, list[str]]) -> str:
    """Modify only recognized Classic action lines; leave all other lines untouched."""
    if set(mapping) != set(ACTIONS):
        raise ValueError("Incorrect number of Wii Classic actions")
    for action, vals in mapping.items():
        if not isinstance(vals, list) or not all(isinstance(x,str) and bool(x.strip()) and not any(c in x for c in "\r\n,=[]") for x in vals):
            raise ValueError(f"Unsupported SDL input in {action}")
        if len(vals) != len(set(vals)):
            raise ValueError(f"Duplicate input for {action}")
    original = text.splitlines(keepends=True)
    out = []
    in_classic = False
    found_section = False
    written = set()
    def fill_missing():
        for action in ACTIONS:
            if action not in written:
                out.append(f"{action} = {', '.join(mapping[action])}\n")
                written.add(action)
    for line in original:
        stripped = line.strip()
        if stripped.startswith("[") and "]" in stripped:
            if in_classic:
                fill_missing()
            in_classic = stripped[1:stripped.index("]")].strip().casefold() in ("classic controller", "classic")
            found_section |= in_classic
        if in_classic and "=" in stripped and not stripped.startswith("#"):
            key = stripped.split("=", 1)[0].strip()
            action = next((a for a in ACTIONS if a.casefold() == key.casefold()), None)
            if action:
                if action not in written:
                    out.append(f"{action} = {', '.join(mapping[action])}\n")
                    written.add(action)
                continue
        out.append(line)
    if in_classic:
        fill_missing()
    if not found_section:
        if out and not out[-1].endswith(("\n", "\r")):
            out.append("\n")
        out.append("\n[Classic Controller]\n")
        fill_missing()
    return "".join(out)


def write_mapping(keys_path: Path, defaults: str, mapping: dict[str, list[str]], backup_dir: Path) -> bool:
    path = Path(keys_path)
    before = path.read_text(encoding="utf-8-sig", errors="replace") if path.is_file() else defaults
    after = update_classic_only(before, mapping)
    if after == before and path.is_file():
        return False
    path.parent.mkdir(parents=True, exist_ok=True)
    backup_dir.mkdir(parents=True, exist_ok=True)
    if path.is_file():
        backup = backup_dir / ("keys-before-kbm-" + dt.datetime.now().strftime("%Y%m%d-%H%M%S-%f") + ".txt")
        backup.write_bytes(path.read_bytes())
    tmp = path.with_suffix(".txt.tmp")
    try:
        tmp.write_text(after, encoding="utf-8", newline="\n")
        os.replace(tmp, path)
    finally:
        if tmp.exists():
            tmp.unlink()
    return True


class KeyboardPanel(tk.Frame):
    def __init__(self, parent, keys_path: Path, defaults: str, backup_dir: Path, input_var: tk.StringVar, sdl_dll: Path | None = None):
        super().__init__(parent, bg=BG)
        self.keys_path = Path(keys_path)
        self.defaults = defaults
        self.backup_dir = Path(backup_dir)
        self.input_var = input_var
        contents = self.keys_path.read_text(encoding="utf-8-sig",errors="replace") if self.keys_path.exists() else defaults
        self.mapping = parse_classic(contents, defaults)
        self.selected = "A"
        self.key_hotspots = []
        self._sdl_get_scancode = None
        self._sdl_library = None
        if sdl_dll and Path(sdl_dll).is_file():
            try:
                self._sdl_library=ctypes.CDLL(str(sdl_dll))
                self._sdl_get_scancode=self._sdl_library.SDL_GetScancodeFromName
                self._sdl_get_scancode.argtypes=[ctypes.c_char_p]
                self._sdl_get_scancode.restype=ctypes.c_int
            except (OSError,AttributeError):
                self._sdl_get_scancode=None
        # The backup directory is a child of the installed launcher folder.
        self.profile_file = self.backup_dir.parent / "keyboard_profiles.json"
        self.saved_profiles = self._load_profiles()
        self._render_ui()

    def _label(self, parent, text, size=10, color=WHITE, bold=False, **opts):
        return tk.Label(parent, text=text, bg=parent.cget("bg"), fg=color,
                        font=("Segoe UI", size, "bold" if bold else "normal"), **opts)

    def _button(self, parent, text, command, highlight=False):
        return tk.Button(parent, text=text, command=command, bg=GOLD if highlight else PANEL2,
                         fg=BG if highlight else WHITE, font=("Segoe UI", 9, "bold"),
                         activebackground="#dec79b", bd=0, padx=12, pady=8, cursor="hand2")

    def _render_ui(self):
        top = tk.Frame(self, bg=BG)
        top.pack(fill="x", pady=(0, 9))
        self._label(top,"KEYBOARD + MOUSE STUDIO",11,GOLD,True).pack(side="left")
        ttk.Combobox(top, textvariable=self.input_var, values=("Auto", "Gamepad", "Keyboard"),
                     state="readonly", width=14).pack(side="right")
        self._label(top,"INPUT SOURCE",9,MUTED).pack(side="right",padx=12)
        presets=tk.Frame(self,bg=BG)
        presets.pack(fill="x",pady=(0,10))
        self._label(presets,"SAVED KEYBOARD PRESETS",9,MUTED,True).pack(side="left",padx=(0,9))
        self.preset_var=tk.StringVar(value="Select a saved preset...")
        self.preset_box=ttk.Combobox(presets,textvariable=self.preset_var,
                                     values=sorted(self.saved_profiles),state="readonly",width=24)
        self.preset_box.pack(side="left")
        self._button(presets,"LOAD",self._load_preset).pack(side="left",padx=(6,0))
        self._button(presets,"SAVE AS...",self._save_preset).pack(side="left",padx=(6,0))
        self._label(self,"Select a Wii Classic input, then click a key, pick a mouse button, or use PRIMARY / ALT to capture.",
                    10,MUTED,wraplength=810,anchor="w",justify="left").pack(fill="x",pady=(0,10))
        main=tk.Frame(self,bg=BG)
        main.pack(fill="both", expand=True)
        left=tk.Frame(main,bg=PANEL,highlightbackground=EDGE,highlightthickness=1,width=345)
        left.pack(side="left",fill="both",padx=(0,12)); left.pack_propagate(False)
        self._label(left,"WII CLASSIC INPUTS",10,GOLD,True).pack(anchor="w",padx=12,pady=(11,6))
        holder=tk.Frame(left,bg=PANEL)
        holder.pack(fill="both",expand=True,padx=10)
        sc=tk.Scrollbar(holder);sc.pack(side="right",fill="y")
        self.tree=ttk.Treeview(holder,columns=("action","primary","alternate"),show="headings",
                               height=14,selectmode="browse",yscrollcommand=sc.set)
        sc.configure(command=self.tree.yview)
        for col,title,width in (("action","Wii",117),("primary","Primary",112),("alternate","Alt",86)):
            self.tree.heading(col,text=title)
            self.tree.column(col,width=width,minwidth=65,stretch=col=="action")
        self.tree.pack(side="left",fill="both",expand=True)
        style=ttk.Style(self)
        style.configure("TLSKB.Treeview", background=PANEL2,fieldbackground=PANEL2,foreground=WHITE,
                        rowheight=25,font=("Segoe UI",9),borderwidth=0)
        style.configure("TLSKB.Treeview.Heading",background=PANEL,foreground=GOLD,font=("Segoe UI",9,"bold"))
        style.map("TLSKB.Treeview",background=[("selected","#79603d")],foreground=[("selected","#ffffff")])
        self.tree.configure(style="TLSKB.Treeview")
        self.tree.bind("<<TreeviewSelect>>",self._on_select)
        self.tree.bind("<Double-1>",lambda _e:self._capture(0))
        bottom_left=tk.Frame(left,bg=PANEL)
        bottom_left.pack(fill="x",padx=10,pady=(7,9))
        self._button(bottom_left,"PRIMARY",lambda:self._capture(0),True).pack(side="left",padx=(0,6))
        self._button(bottom_left,"ALT",lambda:self._capture(1)).pack(side="left",padx=(0,6))
        self._button(bottom_left,"CLEAR",self._clear).pack(side="left")

        right=tk.Frame(main,bg=PANEL,highlightbackground=EDGE,highlightthickness=1)
        right.pack(side="left",fill="both",expand=True)
        self.selected_text=self._label(right,"A",12,WHITE,True,anchor="w")
        self.selected_text.pack(fill="x",padx=14,pady=(11,5))
        self.key_canvas=tk.Canvas(right,background=PANEL2,height=235,highlightthickness=0)
        self.key_canvas.pack(fill="both",expand=True,padx=9,pady=(0,4))
        self.key_canvas.bind("<Configure>",lambda _event:self._draw_keyboard())
        self.key_canvas.bind("<Button-1>",self._virtual_key)
        mouse=tk.Frame(right,bg=PANEL)
        mouse.pack(fill="x",padx=10,pady=(1,5))
        self._label(mouse,"MOUSE BUTTONS",9,GOLD,True).pack(side="left",padx=(0,8))
        for name,short in (("Mouse Left","LEFT"),("Mouse Right","RIGHT"),("Mouse Middle","MIDDLE"),
                           ("Mouse X1","SIDE 1"),("Mouse X2","SIDE 2")):
            self._button(mouse,short,lambda b=name:self._assign(0,b)).pack(side="left",padx=2)
        self._label(right,"Mouse buttons work now. Mouse-look and wheel bindings need a separate runtime update.",
                    9,MUTED,wraplength=440,justify="left").pack(fill="x",padx=12,pady=(2,8))
        footer=tk.Frame(self,bg=BG)
        footer.pack(fill="x",pady=(9,0))
        self.status=self._label(footer,"Bindings are saved to build\\keys.txt when changed.",9,MUTED,anchor="w")
        self.status.pack(side="left",fill="x",expand=True)
        self._button(footer,"RESTORE DEFAULTS",self._restore).pack(side="right")
        self._button(footer,"OPEN KEYS FILE",self._open_file).pack(side="right",padx=7)
        self._refresh_list()

    def _on_select(self,_event=None):
        selection=self.tree.selection()
        if selection:
            self.selected=selection[0]
            self._update_label()
            self._draw_keyboard()

    def _refresh_list(self):
        for action in ACTIONS:
            vals=self.mapping[action]
            self.tree.insert("","end",iid=action,values=(action,vals[0] if vals else "—",vals[1] if len(vals)>1 else "—")) if not self.tree.exists(action) else self.tree.item(action,values=(action,vals[0] if vals else "—",vals[1] if len(vals)>1 else "—"))
        self.tree.selection_set(self.selected)
        self.tree.see(self.selected)
        self._update_label()
        self._draw_keyboard()

    def _update_label(self):
        vals=self.mapping[self.selected]
        self.selected_text.configure(text=f"{self.selected}   •   {', '.join(vals) if vals else 'Unassigned'}")

    def _capture(self, slot: int):
        dialog=tk.Toplevel(self)
        dialog.title("Press a key or mouse button")
        dialog.configure(bg=BG)
        dialog.transient(self.winfo_toplevel())
        dialog.grab_set()
        dialog.geometry("465x180")
        self._label(dialog, f"REMAP {self.selected} — {'PRIMARY' if slot==0 else 'ALTERNATE'}",12,GOLD,True).pack(pady=(23,12))
        self._label(dialog,"Press a keyboard key or click a mouse button here.\nEsc cancels; F11/F12 are reserved by the game.",
                    10,MUTED,justify="center").pack(pady=(0,16))
        def key(ev):
            if ev.keysym=="Escape":
                dialog.destroy();return "break"
            result=normalize_key(ev.keysym)
            if not result or result in RESERVED:
                return "break"
            dialog.destroy(); self._assign(slot,result)
            return "break"
        def mouse(ev):
            value={1:"Mouse Left",2:"Mouse Middle",3:"Mouse Right",8:"Mouse X1",9:"Mouse X2"}.get(ev.num)
            if value:
                dialog.destroy();self._assign(slot,value)
            return "break"
        dialog.bind("<KeyPress>",key)
        dialog.bind("<ButtonPress>",mouse)
        dialog.focus_force()

    def _assign(self, slot:int, physical:str):
        if physical not in KNOWN_KEYS and physical not in MOUSE:
            messagebox.showerror("Unsupported input",f"{physical} isn't a supported key name.",parent=self)
            return
        if physical not in MOUSE and self._sdl_get_scancode is not None:
            if self._sdl_get_scancode(physical.encode('utf-8')) == 0:
                messagebox.showerror("Unsupported key name",f"SDL3 doesn't recognize '{physical}'. Choose another key.",parent=self)
                return
        orig={k:list(v) for k,v in self.mapping.items()}
        vals=list(self.mapping[self.selected])
        while len(vals)<=slot: vals.append("")
        vals[slot]=physical
        self.mapping[self.selected]=[x for x in vals if x]
        # Keep existing extras in other Wii buttons, but prevent accidental double activation:
        # remove the assigned input from other Classic inputs.
        for other in ACTIONS:
            if other != self.selected:
                self.mapping[other]=[x for x in self.mapping[other] if x!=physical]
        if not self._save():
            self.mapping=orig
        self._refresh_list()

    def _clear(self):
        orig={k:list(v) for k,v in self.mapping.items()}
        self.mapping[self.selected]=[]
        if not self._save():self.mapping=orig
        self._refresh_list()

    def _save(self):
        try:
            did=write_mapping(self.keys_path,self.defaults,self.mapping,self.backup_dir)
            self.status.configure(text="Keyboard and mouse bindings saved to E: drive." if did else "Bindings unchanged.",fg=GREEN)
            return True
        except (OSError,ValueError) as exc:
            messagebox.showerror("Unable to save bindings",str(exc),parent=self)
            return False

    def _restore(self):
        if not messagebox.askyesno("Restore keyboard defaults","Restore the original Wii Classic keyboard/mouse assignments?",parent=self):return
        prev=self.mapping
        self.mapping=parse_classic(self.defaults,self.defaults)
        if not self._save():self.mapping=prev
        self._refresh_list()

    def _load_profiles(self):
        if not self.profile_file.exists():return {}
        try:
            data=json.loads(self.profile_file.read_text(encoding="utf-8"))
            profiles=data.get("profiles",{})
            if not isinstance(profiles,dict):return {}
            valid={}
            for name,mp in profiles.items():
                if not isinstance(name,str) or not isinstance(mp,dict) or set(mp)!=set(ACTIONS):continue
                try:
                    update_classic_only(self.defaults,{k:list(v) for k,v in mp.items()})
                    valid[name]={k:list(v) for k,v in mp.items()}
                except (ValueError,TypeError):pass
            return valid
        except (OSError,ValueError,TypeError):return {}

    def _save_preset(self):
        name=simpledialog.askstring("Save keyboard preset","Profile name:",parent=self.winfo_toplevel())
        if not name:return
        name=name.strip()
        if not name or len(name)>48:return
        if name in self.saved_profiles and not messagebox.askyesno("Overwrite preset",f"Replace preset '{name}'?",parent=self):return
        self.saved_profiles[name]={k:list(v) for k,v in self.mapping.items()}
        data={"schema":1,"profiles":self.saved_profiles}
        tmp=self.profile_file.with_suffix(".json.tmp")
        try:
            tmp.write_text(json.dumps(data,indent=2,ensure_ascii=False)+"\n",encoding="utf-8")
            os.replace(tmp,self.profile_file)
            self.preset_box.configure(values=sorted(self.saved_profiles))
            self.preset_var.set(name)
            self.status.configure(text=f"Saved keyboard profile '{name}' to E: drive.",fg=GREEN)
        except OSError as exc:
            messagebox.showerror("Save preset failed",str(exc),parent=self)

    def _load_preset(self):
        name=self.preset_var.get()
        if name not in self.saved_profiles:return
        previous={k:list(v) for k,v in self.mapping.items()}
        self.mapping={k:list(v) for k,v in self.saved_profiles[name].items()}
        if not self._save():self.mapping=previous
        self._refresh_list()

    def _open_file(self):
        if os.name=="nt":
            if not self.keys_path.exists():self._save()
            os.startfile(str(self.keys_path))
        else:
            messagebox.showinfo("Keyboard file",str(self.keys_path),parent=self)

    def _draw_keyboard(self):
        if not self.key_canvas.winfo_exists():return
        c=self.key_canvas
        c.delete("all")
        self.key_hotspots=[]
        width=max(300,c.winfo_width())
        height=max(205,c.winfo_height())
        usable_width=width-20
        cell_h=min(36,(height-17)/5.4)
        for rownum,row in enumerate(KEY_ROWS):
            units=sum(span for _,span in row)
            unit=usable_width/units
            x=10
            y=7+rownum*(cell_h+3)
            for key,span in row:
                kw=unit*span-3
                x2=x+kw
                on=key in self.mapping[self.selected]
                clr="#695535" if on else "#343b34"
                c.create_rectangle(x,y,x2,y+cell_h-3,fill=clr,outline=GOLD if on else EDGE,width=2 if on else 1)
                display={"Left Bracket":"[","Right Bracket":"]","Left Shift":"SHIFT","Right Shift":"SHIFT",
                         "Left Ctrl":"CTRL","Right Ctrl":"CTRL","Left Alt":"ALT","Right Alt":"ALT",
                         "CapsLock":"CAPS","Backspace":"BKSP","Return":"ENTER","Semicolon":";",
                         "Comma":",","Period":".","Slash":"/","Space":"SPACE"}.get(key,key)
                c.create_text((x+x2)/2,y+(cell_h-3)/2,text=display,
                              fill="#fff0cc" if on else WHITE,font=("Segoe UI",8,"bold" if on else "normal"))
                self.key_hotspots.append((x,y,x2,y+cell_h-3,key))
                x+=unit*span

    def _virtual_key(self,event):
        for x1,y1,x2,y2,key in self.key_hotspots:
            if x1<=event.x<=x2 and y1<=event.y<=y2:
                if key not in ("CapsLock",):
                    self._assign(0,key)
                return
