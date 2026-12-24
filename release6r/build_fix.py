#!/usr/bin/env python3
"""Build an isolated Vulkan optimization candidate from local verified inputs.
No network, no admin, no changes to OpenGL, no game-data extraction or recompile
from disc. Only an explicitly approved Vulkan executable/receipt promotion.
"""
from pathlib import Path
import argparse, csv, datetime, hashlib, importlib.util, json, os, re, shutil, subprocess, sys, tempfile, zipfile
HERE=Path(__file__).resolve().parent
CANDIDATE=HERE/'candidate'
SETUP_NAME='TLS_v0.1.0_Extracted_Folder_Setup'
STAMP=lambda:datetime.datetime.now().strftime('%Y%m%d-%H%M%S-%f')

def require(ok,msg):
    if not ok: raise RuntimeError(msg)
def sha(path):
    h=hashlib.sha256()
    with Path(path).open('rb') as f:
        for b in iter(lambda:f.read(1024*1024),b''):h.update(b)
    return h.hexdigest()
def read_json(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def write_json(p,obj):Path(p).write_text(json.dumps(obj,indent=2)+'\n',encoding='utf-8')
def atomic_copy(src,dst):
    with tempfile.NamedTemporaryFile(prefix='.tls-vk-',dir=dst.parent,delete=False) as f:tmp=Path(f.name)
    try:
        shutil.copy2(src,tmp);os.replace(tmp,dst)
    finally:tmp.unlink(missing_ok=True)
def import_file(name,path):
    spec=importlib.util.spec_from_file_location(name,path);mod=importlib.util.module_from_spec(spec)
    sys.modules[name]=mod;spec.loader.exec_module(mod);return mod

def no_game_running():
    if os.name!='nt':raise RuntimeError('The Windows build/update command must run on Windows.')
    task=Path(os.environ.get('SystemRoot',r'C:\Windows'))/'System32/tasklist.exe'
    p=subprocess.run([str(task),'/FI','IMAGENAME eq wiiboot.exe','/FO','CSV','/NH'],capture_output=True,text=True,errors='replace',check=True)
    require(not any(row and row[0].lower()=='wiiboot.exe' for row in csv.reader(p.stdout.splitlines())), 'Close the game before building or installing. No process was terminated.')

def validate_payload():
    manifest=read_json(HERE/'candidate-manifest.json')
    actual={p.relative_to(CANDIDATE).as_posix() for p in CANDIDATE.rglob('*') if p.is_file() and p.suffix!='.pyc' and '__pycache__' not in p.parts}
    require(actual==set(manifest),'Candidate inventory differs. Extract a fresh copy of this ZIP.')
    for rel,digest in manifest.items():require(sha(CANDIDATE/rel)==digest,'Candidate checksum mismatch: '+rel)
    print('PASS: candidate source inventory and hashes',flush=True)

def choose_setup(root,requested):
    if requested:return requested.resolve(strict=True)
    candidates=[]
    for base in (Path.home()/'Downloads',Path.home()/'Desktop',root,HERE.parent,HERE):
        if base.is_dir():
            candidates.extend(sorted(base.glob(SETUP_NAME+'*.zip')))
            candidates.extend(p for p in sorted(base.glob(SETUP_NAME+'*')) if p.is_dir() and (p/'kit/offline').is_dir())
    if candidates:
        print('Using existing local release kit: '+str(candidates[0]),flush=True);return candidates[0].resolve()
    import tkinter as tk
    from tkinter import filedialog,messagebox
    ui=tk.Tk();ui.withdraw()
    try:
        messagebox.showinfo('Existing offline kit','Select your existing v0.1.0 Extracted Folder Setup ZIP. If you only have its extracted folder, cancel the file picker and choose that folder instead.')
        p=filedialog.askopenfilename(title='Select original v0.1.0 Setup ZIP',filetypes=[('ZIP archives','*.zip')])
        if not p:p=filedialog.askdirectory(title='Select extracted v0.1.0 Setup folder')
    finally:ui.destroy()
    require(bool(p),'No existing offline kit was selected. Nothing installed.')
    return Path(p).resolve(strict=True)

def stage_toolchain(source,dst):
    m=read_json(HERE/'local-toolchain-manifest.json');files=m['files'];prefix=m['archive_prefix']
    # All paths are fixed by the shipped manifest; never extract arbitrary ZIP paths.
    for rel in files:
        p=Path(rel);require(not p.is_absolute() and '..' not in p.parts and ':' not in rel,'Invalid toolchain manifest path.')
    if source.is_file():
        require(sha(source)==m['archive_sha256'],'Selected ZIP does not match the exact v0.1.0 Extracted Folder Setup archive. Select the original release ZIP or its extracted folder.')
        with zipfile.ZipFile(source) as z:
            for rel,info in files.items():
                p=dst/rel;p.parent.mkdir(parents=True,exist_ok=True)
                with z.open(prefix+rel) as src,p.open('wb') as f:shutil.copyfileobj(src,f)
                require(p.stat().st_size==info['bytes'] and sha(p)==info['sha256'],'Local kit checksum mismatch: '+rel)
    else:
        if not (source/'kit/offline').is_dir() and (source/SETUP_NAME/'kit/offline').is_dir():source=source/SETUP_NAME
        for rel,info in files.items():
            src=source/rel;p=dst/rel
            require(src.is_file() and src.stat().st_size==info['bytes'] and sha(src)==info['sha256'],'Local kit missing or different: '+rel)
            p.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(src,p)
            require(sha(p)==info['sha256'],'Staged kit checksum mismatch: '+rel)
    print('PASS: exact local toolchain files staged; no downloads',flush=True)

def run(args,cwd,env,log):
    args=list(map(str,args));print('\n> '+subprocess.list2cmdline(args),flush=True)
    with log.open('a',encoding='utf-8') as f:
        f.write('\n> '+subprocess.list2cmdline(args)+'\n');f.flush()
        with subprocess.Popen(args,cwd=str(cwd),env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,encoding='utf-8',errors='replace') as p:
            for line in p.stdout:print(line,end='',flush=True);f.write(line);f.flush()
            rc=p.wait()
    require(rc==0,'Build command failed (exit '+str(rc)+'). See '+str(log))

def get_runtime(root):
    sys.path.insert(0,str(CANDIDATE/'launcher'))
    routing=import_file('tls_fix_routing',CANDIDATE/'launcher/tls_graphics_launch.py')
    project=root/'pc-thelaststory';early=project/'build/unified-graphics-r2'
    gl=routing.resolve_runtime(project,'OpenGL');vk=routing.resolve_runtime(project,'Vulkan')
    require(vk.executable.resolve()==(early/'wiiboot.exe').resolve(),'Expected existing R2 Vulkan runtime; nothing changed.')
    require(gl.executable.resolve()!=(early/'wiiboot.exe').resolve(),'OpenGL is not isolated; nothing changed.')
    return project,early,gl,routing

def stage_generated(project,source):
    tool=import_file('tls_fix_generated',source/'tools/verify_master_generated.py')
    baseline=read_json(source/'tools/master-generated-hashes.json')
    original=project/'build/recomp';out=source/'build/recomp';out.mkdir(parents=True)
    for rel,digest in baseline['files'].items():
        p=original/rel;require(p.is_file(),'Missing existing generated source: '+rel)
        raw=p.read_bytes();require(hashlib.sha256(tool.normalized(rel,raw,None)).hexdigest()==digest,'Existing generated code differs from v0.1.0 baseline: '+rel)
        if rel=='CMakeLists.txt':
            new=b'set(WIIKIT_RUNTIME "'+(source/'wiikit/runtime').resolve().as_posix().encode('utf-8')+b'")'
            raw=tool.RUNTIME.sub(lambda _:new,raw)
        dst=out/rel;dst.parent.mkdir(parents=True,exist_ok=True);dst.write_bytes(raw)
    problems=tool.verify(out,source,baseline)
    require(not problems,'Isolated generated parity failed: '+'; '.join(problems[:8]))
    print('PASS: '+str(len(baseline['files']))+' existing generated files verified; no game disc or extraction needed',flush=True)
    return out

def install_candidate(root,stage):
    no_game_running();project,early,gl,routing=get_runtime(root)
    result=read_json(stage/'candidate-ready.json');exe=stage/'candidate.exe';dll=stage/'candidate-SDL3.dll'
    require(result['project']==str(project.resolve()),'Candidate belongs to a different installation.')
    require(sha(exe)==result['exe_sha256'] and sha(dll)==result['sdl_sha256'],'Candidate file changed after verification.')
    targets={'wiiboot.exe':exe,'SDL3.dll':dll,'Early-Integration.json':stage/'candidate-receipt.json'}
    require(sha(gl.executable)==result['original_gl_sha256'],'OpenGL executable changed since build; nothing installed.')
    for n,h in result['original_vk'].items():require(sha(early/n)==h,'Existing Vulkan installation changed since build: '+n)
    require(sha(targets['Early-Integration.json'])==result['receipt_sha256'],'Candidate receipt checksum mismatch.')
    backup=stage/'backup';backup.mkdir(exist_ok=False)
    for n in targets:shutil.copy2(early/n,backup/n);require(sha(backup/n)==result['original_vk'][n],'Backup checksum mismatch: '+n)
    applied=[]
    try:
        for n,src in targets.items():atomic_copy(src,early/n);applied.append(n)
        routing.resolve_runtime(project,'Vulkan')
        require(sha(gl.executable)==result['original_gl_sha256'],'OpenGL preservation check failed.')
        write_json(stage/'installed.json',{'installed':{n:sha(early/n) for n in targets},'original':result['original_vk'],'project':str(project.resolve())})
    except BaseException:
        for n in reversed(applied):atomic_copy(backup/n,early/n)
        raise
    print('PASS: Vulkan optimization candidate installed. Previous Vulkan executable and receipt backed up at '+str(backup))
    print('OpenGL executable unchanged. Existing launcher, saves, settings, NAND and shader caches untouched.')
    print('This is a BUILD-TESTED candidate, not a hardware-validated public update. Open your normal launcher and select Vulkan.')
    print('6R defaults to exact rendering and lean telemetry. CHECK-6R-MODE.cmd reports next launch. Keep hybrid OFF.')

def rollback(root):
    no_game_running();project,early,gl,routing=get_runtime(root)
    stages=sorted((root/'vk-cache-fix').glob('*/installed.json'),reverse=True)
    require(bool(stages),'No installed candidate receipt found.')
    for rec in stages:
        stage=rec.parent;data=read_json(rec)
        if data['project']==str(project.resolve()) and all(sha(early/n)==h for n,h in data['installed'].items()):break
    else:raise RuntimeError('Current Vulkan files do not match any installed candidate. Nothing restored.')
    for n,h in data['original'].items():require(sha(stage/'backup'/n)==h,'Backup checksum mismatch: '+n)
    gl_before=sha(gl.executable);applied=[]
    current=stage/'rollback-current';current.mkdir(exist_ok=False)
    for n in data['original']:shutil.copy2(early/n,current/n)
    try:
        for n in data['original']:atomic_copy(stage/'backup'/n,early/n);applied.append(n)
        routing.resolve_runtime(project,'Vulkan');require(sha(gl.executable)==gl_before,'OpenGL preservation check failed.')
    except BaseException:
        for n in reversed(applied):atomic_copy(current/n,early/n)
        raise
    print('PASS: previous Vulkan build and receipt restored; OpenGL untouched.')

def build(root,setup,jobs,*,fresh=False):
    no_game_running()
    if fresh:
        # Setup holds the new installation throughout baseline + Vulkan builds.
        require((root/'DEVELOPMENT-HOLD.txt').is_file(),'Fresh-build hold is required.')
        project=root/'pc-thelaststory';early=project/'build/unified-graphics-r2'
        from types import SimpleNamespace
        gl=SimpleNamespace(executable=project/'build/recomp-build/wiiboot.exe')
        baseline=read_json(early/'Early-Integration.json')
        require(baseline.get('project')==str(project.resolve()),'Wrong fresh setup receipt.')
        require(sha(early/'wiiboot.exe')==baseline['exe_sha256'] and sha(early/'SDL3.dll')==baseline['sdl_sha256'],'Fresh setup baseline mismatch.')
        require(sha(gl.executable)==baseline['exe_sha256'],'Fresh OpenGL baseline mismatch.')
    else:project,early,gl,routing=get_runtime(root)
    original_vk={n:sha(early/n) for n in ('wiiboot.exe','SDL3.dll','Early-Integration.json')};original_gl=sha(gl.executable)
    require(shutil.disk_usage(root).free>=8*1024**3,'At least 8 GiB free is needed for the isolated local build.')
    setup=choose_setup(root,setup)
    stage=root/'vk-cache-fix'/STAMP();stage.mkdir(parents=True)
    print('Isolated build: '+str(stage),flush=True)
    log=stage/'build.log';log.touch();candidate=stage/'candidate'
    shutil.copytree(CANDIDATE,candidate,ignore=shutil.ignore_patterns('__pycache__','*.pyc'))
    source=candidate/'source';recomp=stage_generated(project,source)
    kit=stage/'local';stage_toolchain(setup,kit)
    offline=kit/'kit/offline';sdk=kit/'sdk'
    clang=offline/'clang64/bin/clang++.exe';cmake=offline/'cmake/bin/cmake.exe';ninja=offline/'ninja/ninja.exe'
    sdl=kit/'kit/source/SDL3/SDL3-3.4.20/x86_64-w64-mingw32';dll=sdl/'bin/SDL3.dll'
    for p in (clang,cmake,ninja,dll,sdk/'Include/vulkan/vulkan.h',sdk/'Bin/glslangValidator.exe'):
        require(p.is_file(),'Missing staged tool: '+str(p))
    env=os.environ.copy();windows=Path(env.get('SystemRoot',r'C:\Windows'))
    temp=stage/'tmp';temp.mkdir()
    env.update(VULKAN_SDK=str(sdk),PYTHONDONTWRITEBYTECODE='1',PYTHONNOUSERSITE='1',TEMP=str(temp),TMP=str(temp))
    env.pop('PYTHONHOME',None);env.pop('PYTHONPATH',None)
    env['PATH']=os.pathsep.join(map(str,(sdl/'bin',clang.parent,cmake.parent,ninja.parent,sdk/'Bin',windows/'System32',windows)))
    run([sys.executable,'-B',candidate/'compile_spirv.py',source/'wiikit/runtime/tls_vk_efb_copy_spirv.hpp'],candidate,env,log)
    if fresh:
        from build_helpers import normalize_staged_source_times
        normalize_staged_source_times(candidate/'source',sdl)
    out=stage/'build'
    run([cmake,'-S',recomp,'-B',out,'-G','Ninja','-DCMAKE_CXX_COMPILER:FILEPATH='+str(clang),'-DCMAKE_MAKE_PROGRAM:FILEPATH='+str(ninja),'-DCMAKE_BUILD_TYPE:STRING=Release','-DCMAKE_CXX_FLAGS_RELEASE:STRING=-O1','-DTLS_NATIVE_VULKAN:BOOL=ON','-DTLS_VULKAN_INCLUDE_DIR:PATH='+str(sdk/'Include'),'-DWIIKIT_EXTRA:FILEPATH='+str(source/'tools/tls.cmake'),'-DSDL3_DIR:PATH='+str(sdl/'lib/cmake/SDL3')],candidate,env,log)
    run([cmake,'--build',out,'--target','wiiboot','--parallel',jobs],candidate,env,log)
    exe=out/'wiiboot.exe';require(exe.is_file() and exe.stat().st_size>1024*1024,'Missing compiled Windows executable.')
    run([sys.executable,'-B',source/'tools/verify_thp_binary.py','--exe',exe],candidate,env,log)
    features=import_file('tls_fix_features',candidate/'launcher/tls_runtime_features.py').detect(exe,stage)['features']
    require(all(features.values()),'Compiled feature signatures missing: '+', '.join(k for k,v in features.items() if not v))
    binary=exe.read_bytes()
    for signature in (b'gx: native texture retirement enabled;', b'[TLS Vulkan perf] pipeline prewarm:', b'[TLS Vulkan perf] descriptor summary:', b'[TLS Vulkan perf] batch summary:', b'[TLS Vulkan perf] audio health:', b'[TLS Vulkan perf] EFB pool summary:', b'[TLS Vulkan perf] MSAA depth summary:', b'[TLS Vulkan perf] GX stream summary:', b'[TLS Vulkan perf] GPU timestamp summary:', b'[TLS Vulkan perf] XF intern summary:', b'[TLS Vulkan perf] dirty state summary:', b'[TLS Vulkan perf] upload worker summary:', b'[TLS Vulkan SSAO] applied mode=', b'[TLS Vulkan SSAO] startup mode=', b'[TLS Vulkan SSAO] camera mode=', b'[TLS Vulkan SSAO] viewport-v2 strength=2.5 cap=0.30 radius1080=32 taps=32 adaptive_distance=0.9..6', b'RAW AO', b'FILTERED AO', b'EYE DEPTH', b'[TLS Vulkan cache] recipe migration:', b'[TLS Vulkan cache] recipe persistence:', b'key=%s reason=%s persistence=%s', b'[TLS Vulkan concurrency] prep summary:', b'[TLS CPU concurrency] phase profiling enabled;', b'[TLS Vulkan 6B] XF dirty pages=', b'[TLS Vulkan 6B] actual XF UBO bytes=', b'[TLS Vulkan 6B] direct vertex batches=', b'[TLS Vulkan 6B] draw prep jobs=', b'[TLS Vulkan 6B] async submissions=', b'[TLS Vulkan 6C] batch profile vertices=', b'[TLS Vulkan 6C] capacity reasons:', b'[TLS Vulkan 6C] descriptor blocks:', b'[TLS Vulkan 6C] depth consumer=', b'[TLS Vulkan 6D] depth coverage:', b'[TLS Vulkan 6D] pipeline lookahead:', b'[TLS Vulkan 6D] independent fence polling:', b'[TLS Vulkan 6D] PS mirror:', b'[TLS Vulkan 6D] XFB capture interval:', b'XFB record-to-queue-present latency', b'[TLS 6E trace] enabled;', b'wsi_vkQueuePresent', b'vi_clock_lateness', b'[TLS Vulkan 6F] retrace cutoff priority=', b'[TLS Vulkan 6F] driver cache path=', b'vi_tfbl_write', b'vi_selected_address', b'6f_descriptor_update', b'6f_shader_compile_miss', b'[TLS Vulkan 6G] VI field output=', b'6g_field_output', b'6g_field_dispatch', b'6g_vi_timing', b'[TLS Vulkan 6G] exact stage reuse:', b'[TLS Vulkan 6G] descriptor last-key hits=', b'[TLS Vulkan 6H] readback summary:', b'TLS_6R_trace_', b'6h_read_gpu_wait', b'6h_texture_resolve_upload', b'6h_draw_range', b'6h_read_cache_hit', b'[TLS Vulkan 6I] allocation summary:', b'6i_upload_block_create', b'6i_shader_queued', b'6i_shader_join', b'6i_pipeline_join', b'6i_pipeline_sync', b'6j_shader_queue_backpressure', b'[TLS Vulkan 6J] recipe rejected:', b'[TLS Vulkan 6J] SSAO recovered:', b'[TLS Vulkan 6J] shader cache footprint:', b'[TLS Vulkan 6J] cache footprint:', b'6k_vkCreateGraphicsPipelines', b'[TLS Vulkan 6K] lazy shaders:', b'[TLS Vulkan 6K] hybrid summary:', b'[TLS Vulkan 6K] exact module reuse:', b'[TLS Vulkan 6L] texture pool summary:', b'[TLS Vulkan 6L] decoded texture prewarm:', b'[TLS Vulkan 6M] hybrid startup:', b'6l_texture_page_allocate', b'[TLS Vulkan 6M] WSI retirement:', b'[TLS Vulkan 6M] EFB prewarm:', b'[TLS Vulkan 6M] EFB reserve summary:', b'[TLS Vulkan 6M] startup modes:', b'[TLS Vulkan 6M] hybrid build begin:', b'6m_efb_prewarm_hit', b'[TLS Vulkan 6N] EFB allocator:', b'[TLS Vulkan 6N] EFB memory summary:', b'[TLS Vulkan 6N] DrawDone ordering:', b'6n_efb_page_allocate', b'6n_drawdone_batch', b'6n_drawdone_empty', b'[TLS 6O] backtrace stopped:', b'[TLS 6O crash] source=', b'[TLS 6P trace] profile=', b'[TLS 6P trace] writer checkpoints=', b'6p_sdl_poll', b'6p_sdl_handler', b'[TLS Vulkan 6O] capture prefetch:', b'[TLS Vulkan 6O] exact lookahead:', b'[TLS Vulkan 6O] recovered recipe checkpoint:', b'[TLS Vulkan 6O] shader optimization startup:', b'6o_capture_prefetch', b'6o_pipeline_ready', b'[TLS Vulkan 6Q] shader demand priority enabled;', b'[TLS Vulkan 6Q] shader priority:', b'6q_shader_promote', b'[TLS Vulkan 6R] startup prewarm:', b'[TLS Vulkan 6R] startup wave checkpoint begin:', b'[TLS Vulkan 6R] startup wave checkpoint end:', b'[TLS Vulkan 6R] startup prewarm finish:', b'[TLS Vulkan 6R] startup group:'):
        require(signature in binary,'Missing optimization/retirement signature: '+str(signature))
    shutil.copy2(exe,stage/'candidate.exe');shutil.copy2(dll,stage/'candidate-SDL3.dll')
    receipt=read_json(early/'Early-Integration.json');receipt.update(exe_sha256=sha(stage/'candidate.exe'),sdl_sha256=sha(stage/'candidate-SDL3.dll'),source_manifest_sha256=sha(HERE/'candidate-manifest.json'),texture_retirement_candidate='v0.1.1-test-1',optimization_candidate='v0.1.1-opt-test-6r-startup-recovery',release_version='0.1.1-rc1',release_validated=False)
    write_json(stage/'candidate-receipt.json',receipt)
    write_json(stage/'candidate-ready.json',{'project':str(project.resolve()),'exe_sha256':receipt['exe_sha256'],'sdl_sha256':receipt['sdl_sha256'],'receipt_sha256':sha(stage/'candidate-receipt.json'),'original_vk':original_vk,'original_gl_sha256':original_gl,'optimization_candidate':'v0.1.1-opt-test-6r-startup-recovery'})
    print('\nPASS: isolated Windows build and binary checks. No existing executable has been modified.')
    print('Build log: '+str(log))
    if fresh:
        # New install only, still held; never write to the baseline OpenGL slot.
        targets={'wiiboot.exe':stage/'candidate.exe','SDL3.dll':stage/'candidate-SDL3.dll','Early-Integration.json':stage/'candidate-receipt.json'}
        require(sha(gl.executable)==original_gl,'OpenGL baseline changed.')
        for n,h in original_vk.items():require(sha(early/n)==h,'Fresh Vulkan baseline changed: '+n)
        backup=stage/'backup';backup.mkdir()
        for n,h in original_vk.items():
            shutil.copy2(early/n,backup/n);require(sha(backup/n)==h,'Fresh backup mismatch: '+n)
        applied=[]
        try:
            for n,src in targets.items():atomic_copy(src,early/n);applied.append(n)
            require(sha(gl.executable)==original_gl,'OpenGL changed during fresh install.')
            final=read_json(early/'Early-Integration.json')
            require(sha(early/'wiiboot.exe')==final['exe_sha256'] and sha(early/'SDL3.dll')==final['sdl_sha256'],'Fresh candidate verification failed.')
        except BaseException:
            for n in reversed(applied):atomic_copy(backup/n,early/n)
            raise
        print('PASS: frozen 6R Vulkan installed in new held setup; baseline OpenGL unchanged.')
        return stage
    if input('Install this candidate into your existing Vulkan launcher slot? [y/N] ').strip().lower() in ('y','yes'):install_candidate(root,stage)
    else:print('Candidate retained at '+str(stage)+'; use INSTALL-LATEST-FIX.cmd when ready.')

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--root',type=Path,required=True);p.add_argument('--setup',type=Path);p.add_argument('--jobs',type=int,default=2);p.add_argument('--rollback',action='store_true');p.add_argument('--install-latest',action='store_true');p.add_argument('--disable-hybrid',action='store_true');p.add_argument('--disable-texture-pool',action='store_true');p.add_argument('--enable-texture-pool',action='store_true');p.add_argument('--status',action='store_true');p.add_argument('--trace-profile',choices=('lean','full','off'));p.add_argument('--enable-compatibility',action='store_true');p.add_argument('--disable-compatibility',action='store_true');a=p.parse_args()
    require(os.name=='nt','This launcher updater is for Windows.');require(sys.version_info>=(3,10),'Python 3.10+ required.');require(1<=a.jobs<=8,'Jobs must be 1–8.')
    root=a.root.resolve(strict=True);validate_payload()
    require(sum(map(bool,(a.trace_profile,a.disable_hybrid,a.disable_texture_pool,a.enable_texture_pool,a.status,a.enable_compatibility,a.disable_compatibility,a.rollback,a.install_latest)))<=1,'Choose exactly one operation.')
    if a.trace_profile or a.disable_hybrid or a.disable_texture_pool or a.enable_texture_pool or a.status or a.enable_compatibility or a.disable_compatibility:
        no_game_running()
        project,early,_,_=get_runtime(root)
        receipt=read_json(early/'Early-Integration.json')
        require(receipt.get('optimization_candidate')=='v0.1.1-opt-test-6r-startup-recovery','Install 6R before changing diagnostic modes.')
        require(sha(early/'wiiboot.exe')==receipt['exe_sha256'],'Vulkan executable does not match 6R receipt.')
        marker=early/'run-vulkan'/'TLS_6O_HYBRID_ONCE'
        pool_marker=marker.parent/'TLS_6L_TEXTURE_POOL_DISABLED'
        compatibility_markers=[marker.parent/'TLS_6O_SHADER_OPT_DISABLED']
        efb_marker=marker.parent/'TLS_6N_EFB_PAGES_DISABLED'
        drawdone_marker=marker.parent/'TLS_6N_DRAWDONE_DISABLED'
        full_trace=marker.parent/'TLS_6P_FULL_TRACE'
        off_trace=marker.parent/'TLS_6P_TRACE_OFF'
        if a.trace_profile:
            marker.parent.mkdir(exist_ok=True)
            if a.trace_profile=='full':
                full_trace.touch();off_trace.unlink(missing_ok=True)
            elif a.trace_profile=='off':
                off_trace.touch();full_trace.unlink(missing_ok=True)
            else:
                full_trace.unlink(missing_ok=True);off_trace.unlink(missing_ok=True)
        elif a.disable_hybrid:
            marker.unlink(missing_ok=True)
            (marker.parent/'TLS_6K_HYBRID_ENABLED').unlink(missing_ok=True)
            (marker.parent/'TLS_6M_HYBRID_ONCE').unlink(missing_ok=True)
            (marker.parent/'TLS_6N_HYBRID_ONCE').unlink(missing_ok=True)
        elif a.disable_texture_pool:
            pool_marker.parent.mkdir(exist_ok=True);pool_marker.touch()
        elif a.enable_texture_pool:pool_marker.unlink(missing_ok=True)
        elif a.enable_compatibility:
            marker.parent.mkdir(exist_ok=True)
            for path in compatibility_markers:path.touch()
            marker.unlink(missing_ok=True)
        elif a.disable_compatibility:
            for path in compatibility_markers:path.unlink(missing_ok=True)
        print('6R trace profile requested: '+('OFF' if off_trace.is_file() else 'FULL' if full_trace.is_file() else 'LEAN'))
        print('6O new shader optimization requested: '+('NO' if compatibility_markers[0].is_file() else 'YES'))
        print('6N EFB pages requested: '+('NO' if efb_marker.is_file() else 'YES'))
        print('6N ordered DrawDone requested: '+('NO' if drawdone_marker.is_file() else 'YES'))
        print('Hybrid requested for next Vulkan launch: '+('YES' if marker.is_file() else 'NO'))
        print('6L texture pool requested: '+('NO' if pool_marker.is_file() else 'YES'))
        print('Hybrid marker: '+str(marker))
        print('Hybrid must be OFF for release validation. Actual modes are logged at startup; environment overrides take precedence where supported. OpenGL unchanged.')
    elif a.rollback:rollback(root)
    elif a.install_latest:
        stages=sorted((root/'vk-cache-fix').glob('*/candidate-ready.json'),reverse=True)
        stages=[r for r in stages if read_json(r).get('optimization_candidate')=='v0.1.1-opt-test-6r-startup-recovery']
        require(bool(stages),'No completed optimization candidate build found.');install_candidate(root,stages[0].parent)
    else:build(root,a.setup,a.jobs)

if __name__=='__main__':
    try:main()
    except (OSError,ValueError,RuntimeError,ImportError,subprocess.SubprocessError,zipfile.BadZipFile) as e:
        print('STOP: '+str(e),file=sys.stderr);sys.exit(1)
