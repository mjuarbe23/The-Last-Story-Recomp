"""Read-only Wii backup input selection and extracted-tree staging for R2."""
from __future__ import annotations
import re, shutil, stat, struct
from pathlib import Path
from build_helpers import GAME_ID, fail, verify_dol

WII_MAGIC = 0x5D1C9EA3
MAX_FST = 64 * 1024**2
MAX_FILES = 50_000
MIN_FILES = 1000
MAX_FILE = 1_500_000_000
MAX_TOTAL = 10 * 1024**3


def ordinary(path):
    path = Path(path)
    for part in (path, *path.parents):
        try: s = part.lstat()
        except FileNotFoundError: continue
        if stat.S_ISLNK(s.st_mode) or getattr(s, 'st_file_attributes', 0) & getattr(stat, 'FILE_ATTRIBUTE_REPARSE_POINT', 0x400):
            fail('Redirected path refused: ' + str(part))
    return path


def classify(path):
    """Return kind and canonical input; optionally recognize Dolphin DATA folder."""
    path = ordinary(Path(path).absolute()).resolve(strict=True)
    if path.is_dir():
        if (path/'sys').is_dir() and (path/'files').is_dir():
            return 'folder', path
        candidates = [p for p in path.iterdir() if p.name.casefold() == 'data' and p.is_dir()]
        if len(candidates) == 1:
            p = ordinary(candidates[0])
            if (p/'sys').is_dir() and (p/'files').is_dir(): return 'folder', p
        fail('Choose an extracted game DATA folder containing sys/ and files/.')
    if not path.is_file(): fail('Choose a regular game backup file or extracted folder.')
    ext = path.suffix.lower()
    if ext == '.iso': return 'iso', path
    if ext == '.wbfs': return 'wbfs', path
    if re.fullmatch(r'\.wbf[0-9]+', ext): fail('Select the first .wbfs file, not a split companion.')
    fail('Supported game inputs: .iso, .wbfs (with split companions), or extracted folder.')


def image_parts(kind, path):
    """Validate companion paths before the pinned reader opens them."""
    if kind == 'iso':
        parts = [path]
    elif kind == 'wbfs':
        parts_by_index = {}
        for p in path.parent.iterdir():
            if p.stem.casefold() != path.stem.casefold(): continue
            m = re.fullmatch(r'\.wbf([1-9][0-9]*)', p.suffix, re.I)
            if m:
                i = int(m.group(1))
                if i > 99 or i in parts_by_index: fail('Duplicate or excessive WBFS split companions.')
                parts_by_index[i] = p
        if parts_by_index and set(parts_by_index) != set(range(1,max(parts_by_index)+1)):
            fail('Missing WBFS split companion. Keep all parts in the same directory.')
        parts = [path] + [parts_by_index[i] for i in sorted(parts_by_index)]
    else: fail('Not a disc image.')
    for p in parts:
        if not ordinary(p).is_file() or not p.stat().st_size: fail('Missing or empty disc image part: '+str(p))
    with path.open('rb') as f: h = f.read(0x20)
    if kind == 'wbfs' and h[:4] != b'WBFS': fail('Selected .wbfs does not have a WBFS header.')
    if kind == 'iso' and (len(h)<0x20 or h[:6]!=GAME_ID.encode() or int.from_bytes(h[0x18:0x1c],'big')!=WII_MAGIC):
        fail('Selected .iso is not an NTSC-U SLSEXJ Wii disc image.')
    return parts


def safe_component(name):
    reserved={'con','prn','aux','nul','conin$','conout$',*(f'com{i}' for i in '123456789¹²³'),*(f'lpt{i}' for i in '123456789¹²³')}
    if (not name or name in ('.','..') or len(name)>255 or name[-1:] in (' ','.')
        or any(c in name for c in '/\\:*?"<>|') or any(ord(c)<32 for c in name)
        or name.split('.')[0].rstrip(' ').casefold() in reserved):
        fail('Unsafe FST filename: '+repr(name))
    return name


def parse_fst(fst):
    """Parse the Wii FST with bounded counts and collision-safe paths."""
    if not 12 <= len(fst) <= MAX_FST: fail('Invalid FST size.')
    root, parent, count = struct.unpack_from('>III',fst)
    if root != 0x01000000 or parent != 0 or not 1 <= count <= 100_000 or count*12>len(fst):
        fail('Invalid FST root or entry count.')
    names = count*12; stack=[(0,count,'')]; seen=set(); files={}; total=0
    for i in range(1,count):
        while len(stack)>1 and i==stack[-1][1]: stack.pop()
        parent_i,end,prefix=stack[-1]
        if i>=end: fail('Invalid FST directory boundaries.')
        word,a,b=struct.unpack_from('>III',fst,i*12)
        typ=word>>24; off=names+(word&0xffffff)
        if typ not in (0,1) or off>=len(fst): fail('Invalid FST entry.')
        stop=fst.find(b'\0',off,min(len(fst),off+256))
        if stop<0: fail('Invalid FST name.')
        rel=prefix+safe_component(fst[off:stop].decode('latin1'))
        if len(rel)>4096 or rel.casefold() in seen: fail('Conflicting or overlong FST path: '+rel)
        seen.add(rel.casefold())
        if typ:
            if a!=parent_i or not i<b<=end or len(stack)>=128: fail('Invalid FST directory tree.')
            stack.append((i,b,rel+'/'))
        else:
            if b>MAX_FILE: fail('Unreasonable game file size: '+rel)
            total+=b; files[rel]=b
            if len(files)>MAX_FILES or total>MAX_TOTAL: fail('Game file table exceeds safe limits.')
    if not MIN_FILES<=len(files)<=MAX_FILES: fail('Unexpected number of files in game FST.')
    return files


def regular(root,rel,minimum,maximum):
    p=ordinary(root/rel)
    if not p.is_file(): fail('Missing extracted game file: '+rel)
    size=p.stat().st_size
    if not minimum<=size<=maximum: fail('Unexpected file size: '+rel)
    return p


def folder_inventory(root):
    """Only stage runtime-required files; validate sizes against the supplied FST.
    The known DOL hash verifies the revision, not the authenticity of every asset.
    """
    root=ordinary(root)
    if not ordinary(root/'sys').is_dir() or not ordinary(root/'files').is_dir(): fail('Missing sys/ or files/ directory.')
    limits={'sys/boot.bin':(0x440,0x440),'sys/bi2.bin':(0x2000,0x2000),
            'sys/main.dol':(2*1024**2,32*1024**2),'sys/fst.bin':(12,MAX_FST),
            'sys/apploader.img':(0x20,16*1024**2),'ticket.bin':(0x2a4,0x2a4),
            'tmd.bin':(0x1e4,1024**2)}
    result={rel:regular(root,rel,*sizes) for rel,sizes in limits.items()}
    verify_dol(root)
    boot=result['sys/boot.bin'].read_bytes()
    if int.from_bytes(boot[0x18:0x1c],'big')!=WII_MAGIC: fail('Invalid Wii boot magic.')
    fst=result['sys/fst.bin'].read_bytes()
    if int.from_bytes(boot[0x428:0x42c],'big')*4!=len(fst): fail('boot.bin and fst.bin sizes disagree.')
    with result['sys/apploader.img'].open('rb') as f: app=f.read(0x20)
    if 0x20+sum(struct.unpack_from('>II',app,0x14))!=result['sys/apploader.img'].stat().st_size: fail('Invalid apploader size.')
    # DATA title ID must agree between ticket and TMD. (No key material is added.)
    ticket=result['ticket.bin'].read_bytes(); tmd=result['tmd.bin'].read_bytes()
    if ticket[0x1dc:0x1e4]!=tmd[0x18c:0x194]: fail('Ticket and TMD title IDs disagree.')
    if ticket[0x1e0:0x1e4]!=GAME_ID[:4].encode(): fail('Ticket title ID is not SLSE.')
    expected=parse_fst(fst)
    for rel,size in expected.items(): result['files/'+rel]=regular(root,'files/'+rel,size,size)
    # Optional disc metadata; runtime falls back to the game ID if region is absent.
    for rel,size in (('disc/header.bin',0x100),('disc/region.bin',0x20)):
        p=root/rel
        if p.exists() or p.is_symlink(): result[rel]=regular(root,rel,size,size)
    if 'disc/header.bin' in result and result['disc/header.bin'].read_bytes()[:6]!=GAME_ID.encode(): fail('Disc header game ID mismatch.')
    if 'disc/region.bin' in result and int.from_bytes(result['disc/region.bin'].read_bytes()[:4],'big')!=1: fail('Disc region is not USA.')
    print(f'Extracted game validation passed: {len(expected)} FST files, {sum(expected.values())/1e9:.2f} GB.')
    return result


def stage_folder(root,destination):
    if destination.exists() or destination.is_symlink(): fail('Extract destination already exists.')
    inventory=folder_inventory(root)
    destination.mkdir()
    for rel,p in inventory.items():
        out=destination/rel; out.parent.mkdir(parents=True,exist_ok=True)
        ordinary(p)
        # Exclusive output creation; do not copy source metadata, links or extra files.
        with p.open('rb') as src,out.open('xb') as dst: shutil.copyfileobj(src,dst,1024*1024)
    folder_inventory(destination)
    print('Read-only extracted folder staged into new installation.')
