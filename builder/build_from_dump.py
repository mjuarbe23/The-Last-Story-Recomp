#!/usr/bin/env python3
"""R2 source builder: explicit local dependencies, new installation only.
No downloads, system installation, elevation, or game launch. Fresh Windows
build and GPU verification remain required before public distribution.
"""
from __future__ import annotations
import argparse, json, os, shutil, stat, sys
from portable_sdk import verify_sdk, stage_runtime_sdk
from lean_toolchain import folder_subset
from runtime_dlls import copy_runtime_dlls, RUNTIME_HASHES
from game_input import classify, image_parts, folder_inventory, stage_folder
from pathlib import Path
from build_helpers import sha256, fail, run, verify_dol, precheck_game_image, normalize_staged_source_times
ROOT = Path(__file__).resolve().parent.parent
SDL = Path('SDL3/SDL3-3.4.20/x86_64-w64-mingw32')

def redirected(p):
    s=p.lstat()
    return p.is_symlink() or bool(getattr(s,'st_file_attributes',0)&stat.FILE_ATTRIBUTE_REPARSE_POINT)

def ordinary(p):
    p=Path(p)
    for part in (p,*p.parents):
        if part.exists() and redirected(part): fail('Redirected path refused: '+str(part))
    return p

def checked(root, rel, digest):
    p=Path(rel)
    if p.is_absolute() or '..' in p.parts or ':' in rel or '\\' in rel: fail('Unsafe manifest path: '+rel)
    f=ordinary(root/p)
    if not f.is_file() or sha256(f)!=digest: fail('Missing or changed file: '+str(f))
    return f

READER_MODULES=('disc.py','aes.py','rvz.py')
READER_PREFIX='source/pc-thelaststory/wiikit/'

def reader_sources(kit,root=ROOT):
    # Exact earlier private module bytes, verified before creating an install.
    identity=json.loads((root/'builder/local-kit-identity.json').read_text())
    return {n:checked(kit,READER_PREFIX+n,identity['files'][READER_PREFIX+n]) for n in READER_MODULES}

def stage_reader(kit,package,root=ROOT):
    package=ordinary(Path(package))
    if not package.is_dir():fail('Reader staging package missing.')
    for name,src in reader_sources(kit,root).items():
        dst=ordinary(package/name)
        shutil.copy2(src,dst)
        if sha256(dst)!=sha256(src):fail('Staged private reader module changed: '+name)
    print('PASS: pinned private reader, AES and RVZ dependency staged.')

def inventory(root):
    result=set()
    for f in ordinary(root).rglob('*'):
        if redirected(f): fail('Redirected dependency: '+str(f))
        if f.is_file(): result.add(f.relative_to(root).as_posix())
    return result

def verify_source(root=ROOT):
    m=json.loads(ordinary(root/'builder/source-manifest.json').read_text(encoding='utf-8'))
    for rel,digest in m.items(): checked(root,rel,digest)
    # Refuse additional executable/code inputs in copied source folders.
    for name in ('source','launcher','shaders','enhancement-regression','builder','release6r'):
        actual={name+'/'+x for x in inventory(root/name)}
        expected={x for x in m if x.startswith(name+'/')}
        if name=='builder': expected.add('builder/source-manifest.json')
        if actual!=expected: fail('Unexpected or missing source files in '+name)
    print('PASS: R2 source manifest:',len(m),'files')
    return m

def verify_kit(kit, identity=None):
    identity=identity or json.loads((ROOT/'builder/local-kit-identity.json').read_text())
    mf=ordinary(kit/'offline-toolchain-manifest.json')
    digest=sha256(mf)
    private_digest=identity.get('private_multiformat_manifest_sha256')
    if digest not in (identity['folder_offline_manifest_sha256'],private_digest): fail('Use the exact verified local dependency kit.')
    multi=digest==private_digest
    resources = identity['files']
    for rel,h in resources.items(): checked(kit,rel,h)
    # Require exact inventory across the complete kit, not merely selected subfolders.
    files=json.loads(mf.read_text())['files']
    if not multi and folder_subset(files)!=files: fail('Invalid folder-only dependency subset')
    if multi and (not any(r.startswith('offline/python/Lib/site-packages/Crypto/') for r in files) or not all(READER_PREFIX+n in resources for n in READER_MODULES)): fail('Incomplete private image reader kit')
    if inventory(kit) != set(resources)|set(files)|{'offline-toolchain-manifest.json'}:
        fail('Unexpected or missing dependency files in verified kit.')
    if any(not r.startswith('offline/') for r in files): fail('Invalid local toolchain manifest')
    for rel,digest in files.items(): checked(kit,rel,digest)
    actual={'offline/'+x for x in inventory(kit/'offline')}
    if actual!=set(files): fail('Local dependency inventory differs; use a freshly extracted verified kit.')
    print('PASS: local dependency files:',len(files))

def sdk_tools(sdk):
    tools=[sdk/'Bin/glslangValidator.exe',sdk/'Bin/spirv-val.exe',sdk/'Include/vulkan/vulkan.h']
    for f in tools:
        if not ordinary(f).is_file(): fail('Missing locally supplied SDK input: '+str(f))
    return tools[0]

def validate_destination(dest,dump,kit,sdk):
    dest=ordinary(dest.absolute()).resolve(); selected=ordinary(dump.absolute()).resolve(strict=True)
    kind,dump=classify(selected)
    parts=image_parts(kind,dump) if kind!='folder' else [dump]
    if dest.exists() or dest.is_symlink() or not dest.parent.is_dir(): fail('Choose a NEW destination under an existing folder.')
    for protected in (ROOT,kit,sdk,selected,*parts):
        if dest==protected or dest in protected.parents or protected in dest.parents: fail('Destination overlaps protected input: '+str(protected))
    if shutil.disk_usage(dest.parent).free<24*1024**3: fail('At least 24 GiB free is required.')
    return dest,dump

def validate_bundled_destination(dest,package):
    # A single dedicated new subfolder keeps portable setup and game together.
    # Source, kit, SDK, chosen dump and existing destination checks remain in
    # validate_destination; permitting arbitrary children would risk overlap.
    if dest==package or dest in package.parents or (package in dest.parents and dest!=package/'TheLastStory'):
        fail('Choose a new external destination or the dedicated TheLastStory subfolder of this setup.')

def write_receipt(project,exe,dll,compiler,source_manifest,shader_manifest):
    early=project/'build/unified-graphics-r2'
    early.mkdir()
    shutil.copy2(exe,early/'wiiboot.exe'); shutil.copy2(dll,early/'SDL3.dll')
    (early/'nand').mkdir(); (early/'run-vulkan').mkdir()
    shutil.copy2(project/'tools/shaderlist.txt',early/'shaderlist.txt')
    receipt={'schema':1,'status':'early-main-integration','project':str(project.resolve()),
             'checks':{'sdk_build':True,'thp_binary':True},'release_validated':False,
             'exe_sha256':sha256(early/'wiiboot.exe'),'sdl_sha256':sha256(early/'SDL3.dll'),
             'compiler':str(compiler.resolve()),'compiler_sha256':sha256(compiler),
             'source_manifest_sha256':sha256(source_manifest),'shader_manifest_sha256':sha256(shader_manifest)}
    (early/'Early-Integration.json').write_text(json.dumps(receipt,indent=2)+'\n',encoding='utf-8')
    return early

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--kit',type=Path,required=True,help='Locally extracted verified private dependency kit; never uploaded to GitHub')
    p.add_argument('--vulkan-sdk',type=Path,required=True,help='Existing locally supplied Vulkan SDK')
    p.add_argument('--dump',type=Path,help='NTSC-U ISO, WBFS (first segment), or extracted DATA folder'); p.add_argument('--destination',type=Path)
    p.add_argument('--jobs',type=int,default=2); p.add_argument('--verify-only',action='store_true')
    p.add_argument('--desktop-shortcut',action='store_true',help='Opt in to creating a non-overwriting Desktop shortcut')
    p.add_argument('--bundled',action='store_true',help='Use adjacent private portable setup inputs and stage runtime shader tools')
    a=p.parse_args()
    kit=ordinary(a.kit.absolute()).resolve(strict=True); sdk=ordinary(a.vulkan_sdk.absolute()).resolve(strict=True)
    verify_source(); verify_kit(kit); compiler=sdk_tools(sdk)
    if a.bundled:
        if kit!=ROOT.parent/'kit' or sdk!=ROOT.parent/'sdk': fail('Portable inputs must be adjacent to the packaged repository.')
        if (ROOT.parent/'ASSEMBLY-HOLD.txt').exists(): fail('Portable setup assembly incomplete.')
        verify_sdk(sdk)
    compiler_digest=sha256(compiler)
    if a.verify_only: return
    if sys.platform!='win32' or sys.maxsize<2**32: fail('64-bit Windows required for compilation.')
    if not (a.dump and a.destination): fail('Specify both --dump and --destination.')
    if not 1<=a.jobs<=16: fail('Use 1–16 build jobs.')
    dest,dump=validate_destination(a.destination,a.dump,kit,sdk)
    if a.bundled: validate_bundled_destination(dest,ROOT.parent)
    input_kind,dump=classify(dump)
    if input_kind=='folder': folder_inventory(dump)
    else: image_parts(input_kind,dump)
    print('Game input format:',input_kind)
    python=kit/'offline/python/python.exe'; clang=kit/'offline/clang64/bin/clang++.exe'
    cmake=kit/'offline/cmake/bin/cmake.exe'; ninja=kit/'offline/ninja/ninja.exe'
    # Execute only the verified local toolchain. Do not inherit developer path overrides.
    if Path(sys.executable).resolve()!=python.resolve(): fail('Start this script with the verified kit python.exe and -B.')
    if not sys.dont_write_bytecode: fail('Run the builder with Python -B to avoid modifying the source kit.')
    import tkinter
    if input_kind!='folder':
        from Crypto.Cipher import AES
        reader_sources(kit)
    env=os.environ.copy()
    for k in list(env):
        if k.upper().startswith(('PYTHON','CMAKE_','TLS_','WIIKIT_')) or k.upper() in ('CC','CXX','CFLAGS','CXXFLAGS','CPPFLAGS','LDFLAGS','CPATH','LIBRARY_PATH','PKG_CONFIG_PATH','TCL_LIBRARY','TK_LIBRARY','VULKAN_SDK'):
            env.pop(k)
    osroot=Path(env.get('SystemRoot','C:/Windows'))
    env.update(PYTHONHOME=str(python.parent),PYTHONNOUSERSITE='1',PYTHONDONTWRITEBYTECODE='1',VULKAN_SDK=str(sdk),PATH=os.pathsep.join(map(str,(clang.parent,cmake.parent,ninja.parent,python.parent,sdk/'Bin',osroot/'System32',osroot))))
    dest.mkdir(); hold=dest/'DEVELOPMENT-HOLD.txt'; hold.write_text('Incomplete R2 build. Do not launch.\n')
    for d in ('logs','backups','tmp','builds'): (dest/d).mkdir()
    env['TEMP']=env['TMP']=str(dest/'tmp'); log=dest/'logs/builder.log'
    project=dest/'pc-thelaststory'
    ignore=shutil.ignore_patterns('__pycache__','*.pyc')
    shutil.copytree(ROOT/'source',project,ignore=ignore)
    if input_kind!='folder':
        stage_reader(kit,project/'wiikit')
    shutil.copytree(ROOT/'launcher',dest/'TheLastStoryLauncher',ignore=ignore)
    # Local controller photos only; use the neutral icon in source and no game art.
    for rel in json.loads((ROOT/'builder/local-kit-identity.json').read_text())['files']:
        if rel.startswith('payload/launcher/assets/controllers/') and Path(rel).suffix.lower() == '.png':
            target=dest/'TheLastStoryLauncher/assets'/Path(rel).relative_to('payload/launcher/assets')
            target.parent.mkdir(parents=True,exist_ok=True); shutil.copy2(kit/rel,target)
    shutil.copytree(kit/'source/SDL3',dest/'dependencies/SDL3')
    sdl=dest/'dependencies'/SDL; dll=sdl/'bin/SDL3.dll'
    env['PATH']=str(sdl/'bin')+os.pathsep+env['PATH']
    build=project/'build'; build.mkdir()
    # All generated shader outputs stay in the NEW installation.
    work=dest/'shader-build'; work.mkdir()
    shutil.copytree(project/'wiikit/runtime',work/'source/wiikit/runtime',ignore=ignore)
    shutil.copytree(ROOT/'shaders',work/'shaders')
    shutil.copytree(ROOT/'enhancement-regression',work/'enhancement-regression',ignore=ignore)
    for name in ('compile_spirv.py','compile_dual_tev.py','validate_shipped_spirv.py'):
        shutil.copy2(ROOT/name,work/name)
    shader_manifest=work/'shader-inputs.json'
    shader_manifest.write_text(json.dumps({f.relative_to(work).as_posix():sha256(f) for f in sorted((work/'shaders').iterdir()) if f.is_file()},indent=2)+'\n')
    py=[str(python),'-B']
    def execute(args,cwd=project): run(list(map(str,args)),cwd,log,env)
    if input_kind=='folder':
        stage_folder(dump,build/'extract')
    else:
        image_parts(input_kind,dump)
        precheck_game_image(dump,project)
        execute(py+['-m','wiikit.disc',dump,'--extract',build/'extract'])
        folder_inventory(build/'extract')
    dol=verify_dol(build/'extract')
    fonts=build/'fonts'; fonts.mkdir()
    for name in ('font_western.bin','font_japanese.bin','dsp_coef.bin'): shutil.copy2(kit/'offline/fonts'/name,fonts/name)
    execute(py+['tools/sigmatch.py',dol,'--dsy',kit/'resources/totaldb.dsy','--out',build/'sig_guess.tsv'])
    execute(py+['tools/names.py',dol])
    names=(build/'names.tsv').read_text(encoding='utf-8')
    for symbol in ('atnGfx_SwapFrame','atnGfx_PostRetrace','atnTex_Unswizzle'):
        if symbol not in names: fail('Game-critical symbol missing: '+symbol)
    recomp=build/'recomp'
    execute(py+['-m','wiikit.recomp',dol,'--out',recomp,'--symbols',build/'names.tsv','--hooks',project/'tools/tls-hooks.txt'])
    execute(py+[project/'tools/apply_thp_guard.py','--recomp',recomp,'--project',project])
    execute(py+[project/'tools/verify_master_generated.py','--recomp',recomp,'--project',project])
    gate=work/'enhancement-regression/verify_enhancement_regressions.py'
    execute(py+[gate,'--source',project,'--recomp',recomp])
    execute(py+[work/'compile_spirv.py',project/'wiikit/runtime/tls_vk_efb_copy_spirv.hpp'],work)
    execute(py+[work/'validate_shipped_spirv.py'],work)
    execute(py+[work/'compile_dual_tev.py','--audit-only'],work)
    normalize_staged_source_times(project,dest/'dependencies/SDL3')
    out=build/'recomp-build'
    execute([cmake,'-S',recomp,'-B',out,'-G','Ninja','-DCMAKE_CXX_COMPILER:FILEPATH='+str(clang),'-DCMAKE_MAKE_PROGRAM:FILEPATH='+str(ninja),'-DCMAKE_BUILD_TYPE:STRING=Release','-DCMAKE_CXX_FLAGS_RELEASE:STRING=-O1','-DTLS_NATIVE_VULKAN:BOOL=ON','-DTLS_VULKAN_INCLUDE_DIR:PATH='+str(sdk/'Include'),'-DWIIKIT_EXTRA:FILEPATH='+str(project/'tools/tls.cmake'),'-DSDL3_DIR:PATH='+str(sdl/'lib/cmake/SDL3')])
    execute([cmake,'--build',out,'--target','wiiboot','--parallel',a.jobs])
    exe=out/'wiiboot.exe'
    if not exe.is_file() or exe.stat().st_size<1024*1024: fail('Missing compiled unified executable.')
    execute(py+[gate,'--source',project,'--recomp',recomp,'--exe',exe])
    shutil.copy2(dll,out/'SDL3.dll')
    (build/'nand').mkdir(); (build/'run1').mkdir()
    sys.path.insert(0,str(dest/'TheLastStoryLauncher'))
    import tls_launcher_core, tls_runtime_features, tls_graphics_launch
    (build/'keys.txt').write_text(tls_launcher_core.DEFAULT_KEYS,encoding='utf-8')
    report=tls_runtime_features.detect(exe,dest)
    missing=[k for k,v in report['features'].items() if not v]
    if missing: fail('Compiled feature signatures missing: '+', '.join(missing))
    shutil.copy2(ROOT/'builder/source-manifest.json',work/'source-manifest.json')
    if sha256(compiler)!=compiler_digest: fail('Local shader compiler changed during build.')
    receipt_compiler=stage_runtime_sdk(sdk,dest/'runtime/shader-tools') if a.bundled else compiler
    if sha256(receipt_compiler)!=compiler_digest: fail('Runtime shader compiler copy mismatch.')
    early=write_receipt(project,exe,dll,receipt_compiler,work/'source-manifest.json',shader_manifest)
    # Build PATH is temporary; Windows launches both executables with DLLs
    # resolved beside the executable. Stage exact verified runtime DLLs locally.
    installed=copy_runtime_dlls(clang.parent,(out,early))
    rp=early/'Early-Integration.json'
    receipt=json.loads(rp.read_text(encoding='utf-8'))
    receipt['runtime_dlls_sha256']=RUNTIME_HASHES
    rp.write_text(json.dumps(receipt,indent=2)+'\n',encoding='utf-8')
    print('PASS: C++ runtime DLLs staged in both graphics API slots:',len(installed))
    # Build frozen 6R in an isolated directory from verified generated sources;
    # the original OpenGL executable remains the v0.1.0 baseline.
    import importlib.util
    spec=importlib.util.spec_from_file_location('tls_6r_release',ROOT/'release6r/build_fix.py')
    mod=importlib.util.module_from_spec(spec);sys.modules[spec.name]=mod;spec.loader.exec_module(mod)
    mod.validate_payload()
    mod.build(dest,ROOT.parent,a.jobs,fresh=True)
    installed=copy_runtime_dlls(clang.parent,(out,early))
    print('PASS: all runtime DLLs verified after Vulkan build.')
    shutil.copytree(python.parent,dest/'runtime/python',ignore=shutil.ignore_patterns('Crypto','__pycache__','*.pyc'))
    sys.path.insert(0,str(ROOT/'builder/native_launcher'))
    from create_native_launcher import build as native_launcher
    desktop=native_launcher(dest,python,clang.with_name('clang.exe'),env=env)
    (dest/'BUILD-COMPLETED-NOT-HARDWARE-VERIFIED.txt').write_text('v0.1.1 RC1 source build completed; fresh OpenGL/Vulkan gameplay and parity not verified. Contains local game data: do not redistribute.\n')
    hold.unlink()
    try:
        for api in tls_graphics_launch.APIS: tls_graphics_launch.resolve_runtime(project,api)
    except Exception:
        hold.write_text('Launcher routing validation failed. Do not launch.\n'); raise
    print('BUILD COMPLETED (compile checks only). One launcher: '+str(desktop))
    if a.desktop_shortcut:
        import subprocess
        try:
            result=subprocess.run([str(desktop),'--make-desktop-shortcut'],cwd=dest,timeout=25,shell=False)
            print('Shortcut result:',result.returncode,'(0 = created; existing shortcuts are not overwritten)')
        except (OSError,subprocess.TimeoutExpired) as e: print('Shortcut failed; game build remains complete:',e)

if __name__=='__main__':
    try: main()
    except (OSError,ValueError,RuntimeError,KeyError) as e: raise SystemExit('STOP: '+str(e))
