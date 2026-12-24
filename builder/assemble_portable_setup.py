"""Owner-only R2 portable setup assembler. No game input, downloads or elevation."""
from pathlib import Path
import argparse, json, os, shutil, subprocess, sys
from build_from_dump import ROOT, ordinary, verify_source, verify_kit, sdk_tools, checked, fail, sha256
from portable_sdk import stage_sdk, verify_sdk, verify_audited_tools
from lean_toolchain import folder_subset, folder_manifest_bytes, digest
from native_launcher.create_native_launcher import verify_windows_gui_pe

NOTICE='PRIVATE LOCAL TEST ONLY — NOT FOR REDISTRIBUTION\nContains local Wii-related resources, artwork and dependency binaries awaiting rights review.\nNo game ISO or installed game is included. Do not upload this folder or its contents.\nKeep Setup.exe beside kit, sdk and repository.\n'

def safe_output(out,kit,sdk,root=ROOT):
    out=ordinary(out.absolute()).resolve()
    if out.exists() or not out.parent.is_dir(): fail('Choose a new output folder under an existing directory.')
    for p in (kit,sdk,root):
        if out==p or out in p.parents or p in out.parents: fail('Output overlaps an input: '+str(p))
    return out

def copy_verified(root,out,files):
    for rel,digest in files.items():
        src=checked(root,rel,digest); dst=out/rel
        dst.parent.mkdir(parents=True,exist_ok=True); shutil.copy2(src,dst)
        if sha256(dst)!=digest: fail('Copy verification failed: '+rel)

def local_env(kit):
    env=os.environ.copy()
    for k in list(env):
        if k.upper().startswith(('PYTHON','CMAKE_','TLS_','WIIKIT_')) or k.upper() in ('CC','CXX','CFLAGS','CXXFLAGS','CPPFLAGS','LDFLAGS','CPATH','LIBRARY_PATH','PKG_CONFIG_PATH','TCL_LIBRARY','TK_LIBRARY','VULKAN_SDK'):
            env.pop(k)
    osroot=Path(env.get('SystemRoot','C:/Windows'))
    env['PATH']=os.pathsep.join(map(str,(kit/'offline/clang64/bin',osroot/'System32',osroot)))
    return env

def assemble(kit,sdk,out):
    if (ROOT.parent/'PRIVATE-RC-INPUTS.json').exists(): fail('This RC is already assembled. Use the adjacent Setup.exe; retain the complete license/source supplements.')
    if sys.platform!='win32' or sys.maxsize<2**32: fail('Run assembly on 64-bit Windows using your existing Python.')
    kit=ordinary(kit.absolute()).resolve(strict=True); sdk=ordinary(sdk.absolute()).resolve(strict=True)
    out=safe_output(out,kit,sdk)
    m=verify_source(); verify_kit(kit); sdk_tools(sdk); verify_audited_tools(sdk)
    identity=json.loads((ROOT/'builder/local-kit-identity.json').read_text(encoding='utf-8'))
    mf=ordinary(kit/'offline-toolchain-manifest.json')
    if 'private_multiformat_manifest_sha256' in identity:
        lean=mf.read_bytes()
        if digest(lean)!=identity['private_multiformat_manifest_sha256']: fail('Private multi-format kit differs from pinned manifest.')
        files=json.loads(lean)['files']
    else:
        files=folder_subset(json.loads(mf.read_text(encoding='utf-8'))['files'])
        lean=folder_manifest_bytes(files)
        if digest(lean)!=identity['folder_offline_manifest_sha256']: fail('Release-review subset differs from pinned manifest.')
    resources=identity['files']
    needed=sum((kit/rel).stat().st_size for rel in set(files)|set(resources))
    if shutil.disk_usage(out.parent).free<needed+2*1024**3: fail('Insufficient space for portable setup.')
    out.mkdir(); hold=out/'ASSEMBLY-HOLD.txt'; hold.write_text('Assembly incomplete; do not launch.\n',encoding='utf-8')
    (out/'PRIVATE-LOCAL-ONLY.txt').write_text(NOTICE,encoding='utf-8')
    repo=out/'repository'; newkit=out/'kit'; newsdk=out/'sdk'
    print('Copying exact v0.1.1 private review source inputs...',flush=True)
    copy_verified(ROOT,repo,m)
    shutil.copy2(ROOT/'builder/source-manifest.json',repo/'builder/source-manifest.json')
    for rel in ('README.md','CHANGELOG.md'):
        shutil.copy2(ordinary(ROOT/rel),repo/rel)
    shutil.copytree(ROOT/'docs',repo/'docs',dirs_exist_ok=True,ignore=shutil.ignore_patterns('__pycache__','*.pyc'))
    print('Copying pinned x64-only local dependency files; no old setup or installed game...',flush=True)
    copy_verified(kit,newkit,{**resources,**files})
    (newkit/'offline-toolchain-manifest.json').write_bytes(lean)
    print('Staging local Vulkan shader tools and headers...',flush=True)
    stage_sdk(sdk,newsdk)
    verify_source(repo); verify_kit(newkit); verify_sdk(newsdk)
    env=local_env(newkit); clang=newkit/'offline/clang64/bin/clang.exe'
    exe=out/'Setup.exe'; print('Compiling native console-free Setup.exe...',flush=True)
    subprocess.run([str(clang),'-O2','-municode','-mwindows',str(repo/'builder/native_launcher/Setup.c'),'-o',str(exe),'-luser32'],cwd=out,env=env,check=True,timeout=120,shell=False)
    verify_windows_gui_pe(exe)
    # Smoke-test the copied portable tools on this machine, not the original SDK or kit.
    for cmd in ([str(newsdk/'Bin/glslangValidator.exe'),'--version'],[str(newsdk/'Bin/spirv-val.exe'),'--version'],[str(newkit/'offline/python/python.exe'),'-E','-s','-B','-c','import tkinter; print("portable Python/Tk OK")']):
        subprocess.run(cmd,cwd=out,env=env,check=True,timeout=90,shell=False)
    hold.unlink()
    print('PRIVATE SETUP ASSEMBLED:',exe,flush=True)
    print('Keep the entire folder together. Windows GUI/build and clean-machine tests still required.',flush=True)
    return exe

def pick_paths():
    import tkinter as tk
    from tkinter import filedialog
    r=tk.Tk(); r.withdraw()
    try:
        kit=filedialog.askdirectory(title='Select the verified extracted-folder-only kit')
        if not kit: return None
        default=Path('C:/VulkanSDK/1.4.309.0')
        sdk=filedialog.askdirectory(title='Select your existing Vulkan SDK version folder',initialdir=str(default) if default.is_dir() else str(Path.home()))
        if not sdk: return None
        parent=filedialog.askdirectory(title='Choose a parent for the NEW private portable installer folder')
        if not parent: return None
        return Path(kit),Path(sdk),Path(parent)/'TLS_v0.1.0_Extracted_Folder_Review'
    finally: r.destroy()

def main():
    p=argparse.ArgumentParser(description=__doc__); p.add_argument('--kit',type=Path); p.add_argument('--vulkan-sdk',type=Path); p.add_argument('--output',type=Path); a=p.parse_args()
    if any((a.kit,a.vulkan_sdk,a.output)):
        if not all((a.kit,a.vulkan_sdk,a.output)): p.error('Specify all three paths, or none for folder pickers.')
        paths=(a.kit,a.vulkan_sdk,a.output)
    else: paths=pick_paths()
    if paths: assemble(*paths)
if __name__=='__main__':
    try: main()
    except (OSError,ValueError,RuntimeError,KeyError,subprocess.SubprocessError) as e: raise SystemExit('STOP: '+str(e))
