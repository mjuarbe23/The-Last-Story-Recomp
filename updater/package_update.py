"""Assemble the existing source-only updater inventory, without game files."""
from pathlib import Path
import hashlib, json, shutil, sys, argparse
HERE=Path(__file__).resolve().parent
ROOT=HERE.parent
RELEASE=ROOT/"release6r"

def digest(p):
    h=hashlib.sha256()
    with p.open('rb') as f:
        for b in iter(lambda:f.read(1024*1024),b''):h.update(b)
    return h.hexdigest()

def checked(root,rel,expected):
    p=Path(rel)
    if p.is_absolute() or '..' in p.parts or '\\' in rel or ':' in rel:
        raise ValueError("Unsafe source path")
    f=root/p
    if any(x.is_symlink() for x in (f,*f.parents)) or not f.is_file() or digest(f)!=expected:
        raise ValueError("Missing or changed source: "+rel)
    return f

def main(out):
    out=out.resolve()
    if out.exists() or not out.parent.is_dir() or out==ROOT or ROOT in out.parents or out in ROOT.parents:
        raise ValueError("Choose a new directory outside the repository")
    files=json.loads((HERE/"update-files.json").read_text())
    candidate=json.loads((RELEASE/"candidate-manifest.json").read_text())
    expected=set(candidate)
    actual={f.relative_to(RELEASE/"candidate").as_posix() for f in (RELEASE/"candidate").rglob("*") if f.is_file() and '__pycache__' not in f.parts and f.suffix!='.pyc'}
    if len(expected)!=507 or actual!=expected:raise ValueError("Incorrect frozen candidate inventory")
    planned={r:checked(HERE,r,h) for r,h in files.items()}
    planned.update({"candidate/"+r:checked(RELEASE/"candidate",r,h) for r,h in candidate.items()})
    for name in ("candidate-manifest.json","local-toolchain-manifest.json"):
        planned[name]=RELEASE/name
    out.mkdir()
    try:
        for r,f in planned.items():
            dest=out/r;dest.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(f,dest)
            if digest(dest)!=digest(f):raise ValueError("Copy verification failed: "+r)
    except BaseException:
        shutil.rmtree(out);raise
    print("PASS: assembled",len(planned),"verified updater files in",out)
if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__);p.add_argument("output",type=Path);a=p.parse_args()
    try:main(a.output)
    except (ValueError,OSError) as e:raise SystemExit("STOP: "+str(e))
