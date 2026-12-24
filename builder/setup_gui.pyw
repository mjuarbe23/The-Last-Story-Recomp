"""Single R2 builder UI. All compilation and checks are in build_from_dump.py."""
from pathlib import Path
import queue, subprocess, sys, threading, tkinter as tk
from tkinter import filedialog, messagebox, ttk

bundled='--bundled' in sys.argv[1:]
package=Path(__file__).resolve().parents[2]
root=tk.Tk(); root.title('The Last Story — v0.1.1 Setup (Private Multi-Format Review)'); root.geometry('850x550')
root.columnconfigure(1,weight=1); root.rowconfigure(7,weight=1)
kit=Path(sys.executable).resolve().parents[2]
values=[tk.StringVar(value=str(package/'kit' if bundled else kit)),tk.StringVar(value=str(package/'sdk') if bundled else ''),tk.StringVar(),tk.StringVar(value=str(package/'TheLastStory') if bundled else '')]
labels=['Local dependency kit','Local Vulkan SDK','Owned NTSC-U ISO / WBFS / DATA folder','New installation folder (default: beside Setup.exe)']

def browse(i):
    if i==2: path=filedialog.askopenfilename(title='Select NTSC-U ISO or first WBFS segment',filetypes=[('Wii backups','*.iso *.wbfs'),('ISO image','*.iso'),('WBFS image','*.wbfs')])
    elif i==3:
        path=filedialog.askdirectory(title='Choose an existing parent for the NEW game folder')
        if path: path=str(Path(path)/'TheLastStory')
    else: path=filedialog.askdirectory()
    if path: values[i].set(path)
for i,label in enumerate(labels):
    if bundled and i<2: continue
    ttk.Label(root,text=label).grid(row=i,column=0,sticky='w',padx=10,pady=6)
    ttk.Entry(root,textvariable=values[i]).grid(row=i,column=1,sticky='ew',padx=6)
    if i==2:
        choices=ttk.Frame(root);choices.grid(row=i,column=2,padx=10)
        ttk.Button(choices,text='Image',command=lambda:browse(2)).pack(side='left')
        def browse_data():
            path=filedialog.askdirectory(title='Select extracted NTSC-U DATA folder')
            if path: values[2].set(path)
        ttk.Button(choices,text='Folder',command=browse_data).pack(side='left')
    else: ttk.Button(root,text='Browse',command=lambda i=i:browse(i)).grid(row=i,column=2,padx=10)
shortcut=tk.BooleanVar(value=bundled)
ttk.Checkbutton(root,text='Create desktop shortcut after successful build (never overwrite)',variable=shortcut).grid(row=4,column=0,columnspan=3,sticky='w',padx=10)
ttk.Label(root,text='OpenGL baseline + frozen 6R Vulkan. No downloads or existing installation changes.\nISO / WBFS / extracted DATA. Private review candidate.' if bundled else 'OpenGL baseline + frozen 6R Vulkan. No downloads or existing installation changes.\nISO / WBFS / extracted DATA. Development use only.').grid(row=5,column=0,columnspan=3,sticky='w',padx=10,pady=8)
output=tk.Text(root,wrap='word',height=12,state='disabled'); output.grid(row=7,column=0,columnspan=3,sticky='nsew',padx=10,pady=10)
messages=queue.Queue(); running=False

def worker(args):
    try:
        with subprocess.Popen(args,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,encoding='utf-8',errors='replace',shell=False,creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0)) as proc:
            for line in proc.stdout: messages.put(('line',line))
            messages.put(('done',proc.wait()))
    except Exception as e:
        messages.put(('line',str(e)+'\n')); messages.put(('done',1))

def start():
    global running
    paths=[v.get().strip() for v in values]
    if not all(paths): messagebox.showerror('Missing input','Select all four paths.'); return
    dump=Path(paths[2])
    if not (dump.is_dir() or (dump.is_file() and dump.suffix.lower() in ('.iso','.wbfs'))): messagebox.showerror('Invalid input','Select an ISO, first WBFS part, or extracted DATA folder.'); return
    if Path(paths[3]).exists(): messagebox.showerror('Destination exists','Choose a new installation folder.'); return
    python=Path(paths[0])/'offline/python/python.exe'
    if not python.is_file(): messagebox.showerror('Missing Python','Choose the verified local dependency kit.'); return
    if not messagebox.askyesno('Build v0.1.1','Build from your owned game backup into a new folder?\nThis is a private release candidate, not a public release.'): return
    args=[str(python),'-E','-s','-B',str(Path(__file__).with_name('build_from_dump.py')),'--kit',paths[0],'--vulkan-sdk',paths[1],'--dump',paths[2],'--destination',paths[3]]
    if bundled: args.append('--bundled')
    if shortcut.get(): args.append('--desktop-shortcut')
    running=True; button.configure(state='disabled'); threading.Thread(target=worker,args=(args,),daemon=True).start()

def poll():
    global running
    try:
        while True:
            kind,val=messages.get_nowait()
            if kind=='line':
                output.configure(state='normal'); output.insert('end',val); output.see('end'); output.configure(state='disabled')
            else:
                running=False; button.configure(state='normal')
                messagebox.showinfo('Build status','Compilation completed; hardware tests pending.' if val==0 else 'Build stopped. See output and builder log; do not launch incomplete installation.')
    except queue.Empty: pass
    root.after(100,poll)

def close():
    if running: messagebox.showinfo('Build in progress','Keep this window open until the local build process finishes.'); return
    root.destroy()
button=ttk.Button(root,text='Build & Install',command=start); button.grid(row=6,column=0,columnspan=3,pady=8)
root.protocol('WM_DELETE_WINDOW',close); root.after(100,poll); root.mainloop()
