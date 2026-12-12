"""The Last Story Controller Studio v0.8: three authentic photo-reference pads and genuine SDL3 remapping.

No pip dependencies. Never touches NAND saves or executable. Runtime override requires
separately built native input patch. Mappings are physical SDL3 positions, not labels.
"""
from __future__ import annotations
import ctypes
import json
from pathlib import Path
import tkinter as tk
from tkinter import ttk, messagebox

SCHEMA = 1
ART_ROOT = Path(__file__).resolve().parent / "assets" / "controllers"

# Hotspots are calibrated to the photographed physical button positions in fixed 560x345 PNGs.
# Real hardware photos replace approximate silhouettes.
def load_hotspots():
    try:
        data = json.loads((ART_ROOT / "hotspots.json").read_text(encoding="utf-8"))
        for fam in FAMILIES:
            coords = data[fam]
            if set(coords) != set(PHYSICAL):
                raise ValueError("hotspot set mismatch")
            if not all(isinstance(pos, list) and len(pos) == 2 and all(isinstance(v, int) for v in pos) for pos in coords.values()):
                raise ValueError("invalid hotspot coordinates")
        return data
    except (OSError, ValueError, KeyError, TypeError):
        return None

FAMILIES = ("Xbox", "PlayStation", "Nintendo")
ACTIONS = ("A", "B", "X", "Y", "L", "R", "ZL", "ZR", "Plus", "Minus", "Home", "Up", "Down", "Left", "Right")
# SDL face directions are positions regardless of printed brand labels.
PHYSICAL = ("south", "east", "west", "north", "leftshoulder", "rightshoulder", "lefttrigger", "righttrigger", "start", "back", "guide", "dpup", "dpdown", "dpleft", "dpright", "leftstick", "rightstick")
POS = {"A": "east", "B": "south", "X": "north", "Y": "west", "L": "leftshoulder", "R": "rightshoulder", "ZL": "lefttrigger", "ZR": "righttrigger", "Plus": "start", "Minus": "back", "Home": "guide", "Up": "dpup", "Down": "dpdown", "Left": "dpleft", "Right": "dpright"}
LABEL_FACE = {"A": "south", "B": "east", "X": "west", "Y": "north"}
DEFAULT_MAP = {
    "Xbox": {**POS, **LABEL_FACE},
    "PlayStation": {**POS, **LABEL_FACE},
    "Nintendo": dict(POS),
}
TYPE_FAMILY = {2:"Xbox",3:"Xbox",4:"PlayStation",5:"PlayStation",6:"PlayStation",7:"Nintendo",8:"Nintendo",9:"Nintendo",10:"Nintendo"}
COLORS = {"bg":"#161915", "panel":"#20241f", "panel2":"#30362f", "edge":"#40473c", "gold":"#d4b077", "white":"#ece8dd", "muted":"#a6afa1", "green":"#9fbf94"}


def friendly_button(physical, family):
    faces = {
        "Xbox": {"south":"A", "east":"B", "west":"X", "north":"Y"},
        "PlayStation": {"south":"Cross  ✕", "east":"Circle  ○", "west":"Square  □", "north":"Triangle  △"},
        "Nintendo": {"south":"B", "east":"A", "west":"Y", "north":"X"},
    }
    rest = {"leftshoulder": {"Xbox":"LB", "PlayStation":"L1", "Nintendo":"L"},
            "rightshoulder": {"Xbox":"RB", "PlayStation":"R1", "Nintendo":"R"},
            "lefttrigger": {"Xbox":"LT", "PlayStation":"L2", "Nintendo":"ZL"},
            "righttrigger": {"Xbox":"RT", "PlayStation":"R2", "Nintendo":"ZR"},
            "start":{"Xbox":"Menu", "PlayStation":"Options", "Nintendo":"+"},
            "back":{"Xbox":"View", "PlayStation":"Create", "Nintendo":"−"},
            "guide":{"Xbox":"Guide", "PlayStation":"PS", "Nintendo":"Home"},
            "dpup":"D-pad ↑", "dpdown":"D-pad ↓", "dpleft":"D-pad ←", "dpright":"D-pad →",
            "leftstick":"L3", "rightstick":"R3"}
    if physical in faces[family]: return faces[family][physical]
    if isinstance(rest.get(physical), dict): return rest[physical][family]
    return rest.get(physical, physical)


def validate_mapping(mapping):
    if not isinstance(mapping, dict) or set(mapping) != set(ACTIONS):
        raise ValueError("Missing or unexpected Wii Classic inputs in profile")
    if not all(isinstance(v,str) and v in PHYSICAL for v in mapping.values()):
        raise ValueError("Unsupported physical SDL button in profile")
    if len(set(mapping.values())) != len(ACTIONS):
        raise ValueError("The same physical input is assigned to multiple Wii buttons")
    return dict(mapping)


def serialize_padmap(mapping):
    validate_mapping(mapping)
    return ";".join(f"{name}={mapping[name]}" for name in ACTIONS)


class Profiles:
    def __init__(self, path):
        self.path = Path(path)
        self.family_setting = "Auto"
        self.mappings = {f:dict(DEFAULT_MAP[f]) for f in FAMILIES}
        self.load()

    def load(self):
        if not self.path.exists(): return
        try:
            data=json.loads(self.path.read_text(encoding="utf-8"))
            if data.get("schema")!=SCHEMA: return
            family=data.get("controller_type", "Auto")
            if family in ("Auto",)+FAMILIES: self.family_setting=family
            for f in FAMILIES:
                if f in data.get("mappings", {}):
                    try: self.mappings[f]=validate_mapping(data["mappings"][f])
                    except ValueError: pass
        except (OSError,ValueError,TypeError,AttributeError):
            pass

    def save(self):
        self.path.parent.mkdir(parents=True,exist_ok=True)
        data={"schema":SCHEMA, "controller_type":self.family_setting, "mappings":self.mappings}
        tmp=self.path.with_suffix(".tmp")
        tmp.write_text(json.dumps(data,indent=2,ensure_ascii=False)+"\n",encoding="utf-8")
        tmp.replace(self.path)

    def effective_family(self, detected):
        return detected if self.family_setting=="Auto" and detected in FAMILIES else (
            "Xbox" if self.family_setting=="Auto" else self.family_setting)


# SDL3 gamepad button values: SDL_GAMEPAD_BUTTON_SOUTH=0, ..., see SDL3/SDL_gamepad.h
SDL_BUTTONS = {"south":0,"east":1,"west":2,"north":3,"back":4,"guide":5,"start":6,
               "leftstick":7,"rightstick":8,"leftshoulder":9,"rightshoulder":10,
               "dpup":11,"dpdown":12,"dpleft":13,"dpright":14}


class GamepadProbe:
    """Optional live SDL3 detection/capture without installing Python gamepad packages."""
    def __init__(self, dll_path):
        self.dll=None; self.pad=None; self.pad_id=None
        self.error="SDL3 gamepad detection is unavailable"
        self.last_pressed=set()
        self.name=None; self.family=None
        if not dll_path or not Path(dll_path).is_file(): return
        try:
            s=ctypes.CDLL(str(dll_path))
            s.SDL_Init.argtypes=[ctypes.c_uint32]; s.SDL_Init.restype=ctypes.c_bool
            s.SDL_QuitSubSystem.argtypes=[ctypes.c_uint32]
            s.SDL_GetGamepads.argtypes=[ctypes.POINTER(ctypes.c_int)]; s.SDL_GetGamepads.restype=ctypes.POINTER(ctypes.c_uint32)
            s.SDL_free.argtypes=[ctypes.c_void_p]
            s.SDL_PumpEvents.argtypes=[]
            s.SDL_GetGamepadTypeForID.argtypes=[ctypes.c_uint32]; s.SDL_GetGamepadTypeForID.restype=ctypes.c_int
            s.SDL_GetGamepadNameForID.argtypes=[ctypes.c_uint32]; s.SDL_GetGamepadNameForID.restype=ctypes.c_char_p
            s.SDL_OpenGamepad.argtypes=[ctypes.c_uint32]; s.SDL_OpenGamepad.restype=ctypes.c_void_p
            s.SDL_CloseGamepad.argtypes=[ctypes.c_void_p]
            s.SDL_GetGamepadButton.argtypes=[ctypes.c_void_p,ctypes.c_int]; s.SDL_GetGamepadButton.restype=ctypes.c_bool
            s.SDL_GetGamepadAxis.argtypes=[ctypes.c_void_p,ctypes.c_int]; s.SDL_GetGamepadAxis.restype=ctypes.c_int16
            if not s.SDL_Init(0x2000): raise RuntimeError("SDL_Init(SDL_INIT_GAMEPAD) failed")
            self.dll=s; self.error=""
        except (OSError,AttributeError,RuntimeError) as e:
            self.error=str(e)

    def poll(self):
        if not self.dll: return None,None,set(),set()
        s=self.dll
        s.SDL_PumpEvents()
        count=ctypes.c_int()
        ids=s.SDL_GetGamepads(ctypes.byref(count))
        ids_list=[]
        if ids:
            ids_list=[ids[i] for i in range(min(16,max(0,count.value)))]
            s.SDL_free(ctypes.cast(ids,ctypes.c_void_p))
        ident=ids_list[0] if ids_list else None
        if self.pad_id!=ident:
            if self.pad: s.SDL_CloseGamepad(self.pad)
            self.pad=None; self.pad_id=ident; self.last_pressed=set()
            self.pad=s.SDL_OpenGamepad(ident) if ident is not None else None
        if not self.pad:
            self.family=None; self.name=None
            return None,None,set(),set()
        raw=s.SDL_GetGamepadNameForID(ident)
        self.name=raw.decode("utf-8",errors="replace") if raw else "Gamepad"
        typ=s.SDL_GetGamepadTypeForID(ident)
        name_lower=self.name.lower()
        self.family=TYPE_FAMILY.get(typ) or ("PlayStation" if any(t in name_lower for t in ("dualshock","dualsense","playstation")) else "Nintendo" if "switch" in name_lower or "nintendo" in name_lower else "Xbox")
        current={name for name,n in SDL_BUTTONS.items() if s.SDL_GetGamepadButton(self.pad,n)}
        if s.SDL_GetGamepadAxis(self.pad,4)>17000:current.add("lefttrigger")
        if s.SDL_GetGamepadAxis(self.pad,5)>17000:current.add("righttrigger")
        rising=current-self.last_pressed
        self.last_pressed=current
        return self.name,self.family,current,rising

    def close(self):
        if self.dll:
            if self.pad: self.dll.SDL_CloseGamepad(self.pad)
            self.dll.SDL_QuitSubSystem(0x2000)
            self.dll=None; self.pad=None


class ControllerPanel(tk.Frame):
    """Premium controller studio page; stores full Wii Classic mappings independently."""
    def __init__(self,parent,profiles,probe,changed=None):
        super().__init__(parent,bg="#10120F")
        self.profiles=profiles; self.probe=probe
        self.changed=changed
        self.detected=None; self.device_name=None; self.pressed=set();self.capture=False
        self.selected="A"
        self.hovered=None
        self._pad_images={}
        self._image_rect=None
        self._hotspots=load_hotspots()
        self.family_var=tk.StringVar(value=profiles.family_setting)
        self.type_header=tk.Frame(self,bg="#10120F")
        self.type_header.pack(fill="x",pady=(0,10))
        tk.Label(self.type_header,text="CONTROLLER STUDIO",font=("Segoe UI",10,"bold"),fg="#D4B077",bg="#10120F").pack(side="left")
        types=ttk.Combobox(self.type_header,textvariable=self.family_var,values=("Auto",)+FAMILIES,state="readonly",width=17)
        types.pack(side="right")
        tk.Label(self.type_header,text="CONTROLLER FAMILY",font=("Segoe UI",9),fg="#a6afa1",bg="#10120F").pack(side="right",padx=12)
        types.bind("<<ComboboxSelected>>",self._switch_family)

        main=tk.Frame(self,bg="#10120F")
        main.pack(fill="both",expand=True)
        card=tk.Frame(main,bg=COLORS["panel"],highlightthickness=1,highlightbackground=COLORS["edge"])
        card.pack(side="left",fill="both",expand=True,padx=(0,12))
        self.family_title=tk.Label(card,anchor="w",text="",bg=COLORS["panel"],fg=COLORS["white"],font=("Segoe UI",15,"bold"))
        self.family_title.pack(fill="x",padx=17,pady=(14,0))
        self.device_line=tk.Label(card,anchor="w",text="",bg=COLORS["panel"],fg=COLORS["muted"],font=("Segoe UI",9))
        self.device_line.pack(fill="x",padx=17,pady=(4,0))
        self.canvas=tk.Canvas(card,width=500,height=304,bg=COLORS["panel"],bd=0,highlightthickness=0)
        self.canvas.pack(fill="both",expand=True,padx=5,pady=(8,8))
        self.canvas.bind("<Configure>",lambda _e:self._draw())
        self.canvas.bind("<Button-1>", self._pad_click)
        self.canvas.bind("<Motion>", self._pad_move)
        self.canvas.bind("<Leave>", self._pad_leave)
        self.caption=tk.Label(card,text="Select a Wii Classic action on the right, then click a button here.",bg=COLORS["panel"],fg=COLORS["muted"],font=("Segoe UI",9),wraplength=520)
        self.caption.pack(fill="x",padx=14,pady=(0,14))

        side=tk.Frame(main,bg=COLORS["panel"],highlightbackground=COLORS["edge"],highlightthickness=1,width=260)
        side.pack(side="right",fill="y")
        side.pack_propagate(False)
        tk.Label(side,text="WII CLASSIC INPUTS",bg=COLORS["panel"],fg=COLORS["gold"],font=("Segoe UI",10,"bold"),anchor="w").pack(fill="x",padx=14,pady=(15,8))
        holder=tk.Frame(side,bg=COLORS["panel"]);holder.pack(fill="both",expand=True,padx=12)
        scroll=tk.Scrollbar(holder);scroll.pack(side="right",fill="y")
        self.actions=tk.Listbox(holder,font=("Consolas",11),bg=COLORS["panel2"],fg=COLORS["white"],selectbackground="#775d38",selectforeground="#ffffff",height=13,bd=0,highlightthickness=0,yscrollcommand=scroll.set,exportselection=False)
        self.actions.pack(side="left",fill="both",expand=True)
        scroll.configure(command=self.actions.yview)
        self.actions.bind("<<ListboxSelect>>",self._select_action)
        tk.Label(side,text="REMAP SELECTED INPUT",bg=COLORS["panel"],fg=COLORS["muted"],font=("Segoe UI",9,"bold"),anchor="w").pack(fill="x",padx=14,pady=(9,4))
        self.target_var=tk.StringVar()
        self.target=tk.Label(side,textvariable=self.target_var,bg=COLORS["panel"],fg=COLORS["white"],font=("Segoe UI",11,"bold"),anchor="w")
        self.target.pack(fill="x",padx=14,pady=(0,8))
        self.capture_btn=tk.Button(side,text="PRESS A BUTTON...",bg="#D4B077",fg="#151714",activebackground="#e5ca94",bd=0,relief="flat",font=("Segoe UI",9,"bold"),padx=9,pady=8,command=self._capture)
        self.capture_btn.pack(fill="x",padx=13,pady=(0,6))
        self.choice=tk.StringVar()
        self.physical_combo=ttk.Combobox(side,textvariable=self.choice,values=(),state="readonly")
        self.physical_combo.pack(fill="x",padx=13,pady=(0,6))
        tk.Button(side,text="ASSIGN SELECTED BUTTON",bg=COLORS["panel2"],fg=COLORS["white"],bd=0,relief="flat",font=("Segoe UI",9),pady=7,command=self._choose).pack(fill="x",padx=13,pady=(0,12))

        bottom=tk.Frame(self,bg="#10120F")
        bottom.pack(fill="x",pady=(11,0))
        self.status=tk.Label(bottom,text="",fg=COLORS["muted"],bg="#10120F",font=("Segoe UI",9),anchor="w")
        self.status.pack(side="left",fill="x",expand=True)
        for text,method in (("RESTORE RECOMMENDED",self._restore),("SAVE PROFILE",self._save)):
            tk.Button(bottom,text=text,command=method,bg=COLORS["panel2"],fg=COLORS["white"],bd=0,relief="flat",pady=9,padx=14,font=("Segoe UI",9,"bold")).pack(side="right",padx=(8,0))
        self.after(80,self._poll)
        self._refresh_view()
        self.actions.selection_set(0)

    def family(self): return self.profiles.effective_family(self.detected)
    def mapping(self): return self.profiles.mappings[self.family()]

    def _switch_family(self,event=None):
        self.profiles.family_setting=self.family_var.get()
        self.capture=False
        self.hovered=None
        self._refresh_view()
        self.profiles.save()
        if self.changed:self.changed()

    def _refresh_view(self):
        f=self.family(); mapping=self.mapping()
        self.family_title.configure(text={"Xbox":"XBOX SERIES CONTROLLER", "PlayStation":"PLAYSTATION DUALSENSE", "Nintendo":"NINTENDO SWITCH PRO · CLASSIC PRESET"}[f])
        dev=self.device_name if self.device_name else "No gamepad detected · use manual selection"
        self.device_line.configure(text=dev)
        self.actions.delete(0,"end")
        for action in ACTIONS:
            glyph=friendly_button(mapping[action],f)
            self.actions.insert("end",f" {action:<6}  {glyph[:16]}")
        idx=ACTIONS.index(self.selected)
        self.actions.selection_set(idx)
        self.actions.see(idx)
        self.target_var.set(f"{self.selected}  ←  {friendly_button(mapping[self.selected],f)}")
        self.physical_choices=[friendly_button(v,f) + "  |  " + v for v in PHYSICAL]
        self.physical_choices.sort()
        self.choice.set(next((v for v in self.physical_choices if v.endswith("|  "+mapping[self.selected])),self.physical_choices[0]))
        self.physical_combo.configure(values=self.physical_choices)
        self._draw()

    def _select_action(self,event=None):
        inds=self.actions.curselection()
        if not inds:return
        next_action=ACTIONS[inds[0]]
        if self.selected==next_action:return
        self.selected=next_action
        self._refresh_view()

    def _capture(self):
        if not self.probe.dll:
            messagebox.showinfo("Controller detection", "SDL3 device capture is not available. Choose a physical button from the dropdown instead.",parent=self)
            return
        if not self.device_name:
            messagebox.showinfo("No controller", "Connect a compatible controller, or assign a button using the dropdown.",parent=self)
            return
        self.capture=not self.capture
        self.capture_btn.configure(text="PRESS BUTTON NOW..." if self.capture else "PRESS A BUTTON...")
        self.status.configure(text="Press one physical controller button; Esc is not used.")

    def _choose(self):
        val=self.choice.get().split("|",1)
        if len(val)!=2:return
        self._assign(val[-1].strip())

    def _assign(self,physical):
        if physical not in PHYSICAL:return
        mapping=self.mapping()
        old=mapping[self.selected]
        if physical==old:return
        prior=next((a for a,v in mapping.items() if v==physical and a!=self.selected),None)
        if prior: mapping[prior]=old  # swap; prevents conflicting duplicate bindings
        mapping[self.selected]=physical
        self.profiles.save()
        self._refresh_view()
        self.status.configure(text=f"{self.selected} mapped to {friendly_button(physical,self.family())}. Profile saved.")
        if self.changed:self.changed()

    def _restore(self):
        f=self.family()
        if messagebox.askyesno("Restore recommended",f"Restore the recommended {f} Wii Classic mapping?",parent=self):
            self.profiles.mappings[f]=dict(DEFAULT_MAP[f]);self.profiles.save();self._refresh_view()
            self.status.configure(text=f"Restored {f} recommended layout.")

    def _save(self):
        self.profiles.save()
        self.status.configure(text=f"Saved {self.family()} profile on E: drive.")

    def _poll(self):
        if not self.winfo_exists():return
        try:
            name,family,pressed,rising=self.probe.poll()
            changed=(name!=self.device_name or family!=self.detected or pressed!=self.pressed)
            self.device_name=name;self.detected=family;self.pressed=pressed
            if self.capture and rising:
                for p in PHYSICAL:
                    if p in rising:
                        self.capture=False
                        self.capture_btn.configure(text="PRESS A BUTTON...")
                        self._assign(p)
                        break
            if changed:
                if self.family_var.get()=="Auto":
                    # refresh is cheap on device changes; regular pressed-only updates redraw canvas
                    if self.family()!=getattr(self,"_last_family",None):self._refresh_view()
                self._last_family=self.family()
                if name!=self.device_line.cget("text"):self.device_line.configure(text=name or "No gamepad detected · use manual selection")
                self._draw()
        except (OSError,ValueError,RuntimeError):pass
        self.after(80,self._poll)

    def _draw(self):
        """Draw authentic controller photos and clickable hardware-calibrated hotspots.

        The PNGs are built at install-time from user-selected local reference
        photographs with original license credits. No third-party Python packages are needed.
        """
        c=self.canvas
        if not c.winfo_exists(): return
        c.delete("all")
        self._image_rect=None
        w=max(c.winfo_width(), 480)
        h=max(c.winfo_height(), 296)
        fam=self.family()
        accent={"Xbox":"#86c894", "PlayStation":"#84b5ec", "Nintendo":"#d6b285"}[fam]
        if not self._hotspots:
            c.create_text(w/2,h/2,text="Controller photos unavailable\nRun the offline photo installer to select images",fill="#d7bb8e",font=("Segoe UI",12),justify="center")
            return
        # Use the largest pre-rendered asset that fits in the available canvas.
        # 480 is safe on the original 1180 x 780 launcher. No extra libraries.
        width=480
        if w>=552 and h>=340: width=540
        if w>=618 and h>=386: width=600
        key=(fam,width)
        if key not in self._pad_images:
            try:
                self._pad_images[key]=tk.PhotoImage(file=str(ART_ROOT / f"{fam.lower()}-{width}.png"))
            except (OSError,tk.TclError):
                c.create_text(w/2,h/2,text="Controller asset missing: "+fam,fill="#d7bb8e",font=("Segoe UI",12))
                return
        img=self._pad_images[key]
        iw,ih=img.width(),img.height()
        ox=max(0,(w-iw)//2)
        oy=max(0,(h-ih)//2)
        c.create_image(ox,oy,anchor="nw",image=img)
        self._image_rect=(ox,oy,iw,ih)
        self.hit_coords=self._hotspots[fam]
        selected_physical=self.mapping()[self.selected]
        for phys,pos in self.hit_coords.items():
            x=ox+pos[0]*iw/560
            y=oy+pos[1]*ih/345
            active=phys in self.pressed
            chosen=phys==selected_physical
            hovered=phys==self.hovered
            if not (active or chosen or hovered):continue
            if phys in ("lefttrigger","righttrigger","leftshoulder","rightshoulder"):
                rw=39*iw/560;rh=14*ih/345
                c.create_rectangle(x-rw,y-rh,x+rw,y+rh,outline="#f0d9a8" if chosen else accent,
                                   width=3 if chosen else 2)
            else:
                r=(35 if phys.endswith('stick') else 22 if phys in ("south","east","west","north") else 15)*iw/560
                c.create_oval(x-r,y-r,x+r,y+r,outline="#f0d9a8" if chosen else accent,
                              width=3 if chosen else 2)
                if active:
                    c.create_oval(x-r-3,y-r-3,x+r+3,y+r+3,outline=accent,width=2)
        if self.hovered:
            label=friendly_button(self.hovered,fam)
            action=next((a for a,p in self.mapping().items() if p==self.hovered), "Unassigned")
            # Keep label legible even over white PlayStation body.
            cx=w/2
            y=min(h-7, oy+ih+13)
            c.create_text(cx,y,text=f"{label}  →  Wii Classic {action}",fill=accent,font=("Segoe UI",10,"bold"))

    def _nearest_pad_button(self, x, y):
        rect=self._image_rect
        if not rect:return None
        ox,oy,iw,ih=rect
        if not (ox<=x<=ox+iw and oy<=y<=oy+ih):return None
        nx=(x-ox)*560/iw;ny=(y-oy)*345/ih
        fam=self.family()
        near=None;score=float('inf')
        for phys,(bx,by) in self._hotspots[fam].items():
            dx=nx-bx;dy=ny-by
            if phys in ("leftshoulder","rightshoulder","lefttrigger","righttrigger"):
                # Shallow, wide hit areas for shoulder and trigger artwork.
                dist=(dx/40)**2+(dy/14)**2
            elif phys in ("leftstick","rightstick"):
                dist=(dx/32)**2+(dy/32)**2
            else:
                dist=(dx/19)**2+(dy/19)**2
            if dist < 1 and dist < score:
                near=phys;score=dist
        return near

    def _pad_click(self, e):
        phys=self._nearest_pad_button(e.x,e.y)
        if phys:self._assign(phys)

    def _pad_move(self, e):
        phys=self._nearest_pad_button(e.x,e.y)
        if phys!=self.hovered:
            self.hovered=phys
            self.canvas.configure(cursor="hand2" if phys else "")
            self._draw()

    def _pad_leave(self, e):
        if self.hovered:
            self.hovered=None
            self.canvas.configure(cursor="")
            self._draw()
