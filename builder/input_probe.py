"""Read-only local input validation without rebuilding or extracting a game."""
from pathlib import Path
import argparse,shutil,tempfile,sys,json
from build_from_dump import ROOT,verify_source,verify_kit,reader_sources,stage_reader
from build_helpers import precheck_game_image
from game_input import classify,image_parts,folder_inventory
def main():
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('--dump',type=Path);a=p.parse_args()
 kit=ROOT.parent/'kit';verify_source();verify_kit(kit)
 if a.dump is None:
  import tkinter as tk
  from tkinter import filedialog,messagebox
  ui=tk.Tk();ui.withdraw()
  try:
   choice=messagebox.askyesnocancel('Read-only input check','Check an ISO or WBFS image?\nYes: image. No: extracted folder. Cancel: stop.')
   if choice is None:return
   name=filedialog.askopenfilename(filetypes=[('ISO or WBFS','*.iso *.wbfs')]) if choice else filedialog.askdirectory()
   if not name:return
   a.dump=Path(name)
  finally:ui.destroy()
 kind,dump=classify(a.dump)
 if kind=='folder':folder_inventory(dump)
 else:
  image_parts(kind,dump)
  reader_sources(kit)
  # Load the verified earlier reader in a fresh temporary package; no
  # persistent extracted files or game data and no writes to input.
  with tempfile.TemporaryDirectory(prefix='tls-input-check-') as temp:
   t=Path(temp);pkg=t/'wiikit';pkg.mkdir()
   shutil.copy2(ROOT/'source/wiikit/__init__.py',pkg/'__init__.py')
   stage_reader(kit,pkg);precheck_game_image(dump,t)
 print('PASS: '+kind+' ID / original DOL / FST precheck; no game build performed.')
if __name__=='__main__':
 try:main()
 except (OSError,RuntimeError,ValueError,ImportError) as e:raise SystemExit('STOP: '+str(e))
