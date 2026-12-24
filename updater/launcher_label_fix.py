"""Version-label-only installer; does not rebuild or modify game data."""
from pathlib import Path
import argparse, hashlib, json, os, stat, tempfile
HERE=Path(__file__).resolve().parent
ALLOWED_UI_HASHES = ['43ab3d52b92400a7432429df98f2dd67e1ef18abedcad783f73a18e04bd3ae15', '06b0d6ad62be112dbda69753892d5292f001be343af2fdb51dcf6eb7b8ee1e84', 'a1eeb94e699d4f87efc6b6a9a30f6cb15924842e06423c0f6f7087bd6df381c6']
PAYLOAD_SHA256 = 'a1eeb94e699d4f87efc6b6a9a30f6cb15924842e06423c0f6f7087bd6df381c6'
CANDIDATE_SHA256 = 'cd08958441f6b7c9ecddcde51b73b0b284b077a99f43bf832e61d84a6dc73ce1'
CANDIDATE = "v0.1.1-opt-test-6r-startup-recovery"

def sha(p):
    h=hashlib.sha256()
    with p.open("rb") as f:
        for b in iter(lambda:f.read(1024*1024),b""):h.update(b)
    return h.hexdigest()

def ordinary(path):
    for p in (path,*path.parents):
        if p.is_symlink() or (p.exists() and getattr(p.lstat(),"st_file_attributes",0)&getattr(stat,"FILE_ATTRIBUTE_REPARSE_POINT",0x400)):
            raise ValueError("Redirected path refused: "+str(p))
    return path

def plan(root):
    root=ordinary(root.absolute())
    target=ordinary(root/"TheLastStoryLauncher/TheLastStoryLauncher.py")
    payload=ordinary(HERE/"TheLastStoryLauncher.py")
    if not target.is_file() or sha(target) not in ALLOWED_UI_HASHES:
        raise ValueError("Launcher file missing or customized. No label changes made.")
    if not payload.is_file() or sha(payload)!=PAYLOAD_SHA256:
        raise ValueError("Label patch payload mismatch.")
    return target, target.read_bytes(), payload.read_bytes()

def verify_release(root):
    project=ordinary(root/"pc-thelaststory"); early=ordinary(project/"build/unified-graphics-r2")
    if (root/"DEVELOPMENT-HOLD.txt").exists():raise ValueError("Installation is on development hold.")
    d=json.loads(ordinary(early/"Early-Integration.json").read_text(encoding="utf-8"))
    if d.get("schema")!=1 or d.get("status")!="early-main-integration" or Path(d["project"]).resolve()!=project.resolve() or d.get("checks")!={"sdk_build":True,"thp_binary":True} or d.get("release_validated") is not False:
        raise ValueError("Invalid R2 receipt.")
    explicit=d.get("release_version") in ("0.1.1-rc1","0.1.1")
    if not explicit and d.get("release_version") is None:
        marker=root/"BUILD-COMPLETED-NOT-HARDWARE-VERIFIED.txt"
        explicit=marker.is_file() and ordinary(marker).read_text(encoding="utf-8").startswith("v0.1.1 RC1 source build completed;")
    if not explicit or d.get("optimization_candidate")!=CANDIDATE or d.get("source_manifest_sha256")!=CANDIDATE_SHA256:
        raise ValueError("Not the matching installed v0.1.1 release candidate. Apply the updater first.")
    for name,key in (("wiiboot.exe","exe_sha256"),("SDL3.dll","sdl_sha256")):
        if sha(ordinary(early/name))!=d[key]:raise ValueError("Runtime checksum mismatch: "+name)
    compiler=Path(d["compiler"])
    if not compiler.is_absolute() or compiler.name.lower()!="glslangvalidator.exe" or sha(ordinary(compiler))!=d["compiler_sha256"]:
        raise ValueError("Shader compiler verification failed.")
    for name in ("nand","run-vulkan"):
        if not ordinary(early/name).is_dir():raise ValueError("Incomplete Vulkan runtime: "+name)

def atomic_write(path,data):
    fd,tmp=tempfile.mkstemp(prefix=".tls-label-",dir=path.parent)
    try:
        with os.fdopen(fd,"wb") as f:f.write(data)
        os.replace(tmp,path)
    finally:
        if os.path.exists(tmp):os.unlink(tmp)

def apply(root,planned=None):
    root=root.absolute()
    target,old,new=planned if planned is not None else plan(root)
    verify_release(root)
    if target.read_bytes()!=old:raise ValueError("Launcher changed during update.")
    if old==new:
        print("PASS: release-aware launcher label already installed.")
        return False
    atomic_write(target,new)
    if sha(target)!=PAYLOAD_SHA256:
        atomic_write(target,old)
        raise ValueError("Label write verification failed; original restored.")
    print("PASS: launcher displays v0.1.1 for the installed release; rollback displays v0.1.0.")
    return True

if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__);p.add_argument("--root",required=True,type=Path);a=p.parse_args()
    try:apply(a.root)
    except (OSError,ValueError,TypeError,KeyError) as e:raise SystemExit("STOP: "+str(e))
