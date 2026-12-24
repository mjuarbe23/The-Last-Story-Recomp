"""Synthetic backup tests: no original game data or console keys included."""
import hashlib, struct, tempfile, unittest
from pathlib import Path
from unittest.mock import patch
import game_input as g
import build_helpers as h


def write(p,data):
    p.parent.mkdir(parents=True,exist_ok=True); p.write_bytes(data); return p


def fixture(root):
    # Synthetic FST: root plus 1000 files, including one nonempty file.
    names=bytearray(); entries=[(0x01000000,0,1001)]
    for i in range(1000):
        entries.append((len(names),0x100000+i,3 if i==0 else 0))
        names+=f'file{i:04d}.dat\0'.encode()
        write(root/'files'/f'file{i:04d}.dat',b'abc' if i==0 else b'')
    fst=b''.join(struct.pack('>III',*e) for e in entries)+names
    fst+=bytes(-len(fst)%4)
    boot=bytearray(0x440); boot[:6]=b'SLSEXJ'; struct.pack_into('>I',boot,0x18,g.WII_MAGIC)
    struct.pack_into('>I',boot,0x428,len(fst)//4)
    dol=bytearray(2*1024**2); struct.pack_into('>I',dol,0,0x100); struct.pack_into('>I',dol,0x90,len(dol)-0x100)
    ticket=bytearray(0x2a4); tmd=bytearray(0x1e4); title=b'\0\1\0\0SLSE'; ticket[0x1dc:0x1e4]=title; tmd[0x18c:0x194]=title
    for rel,data in {'sys/boot.bin':boot,'sys/bi2.bin':bytes(0x2000),'sys/main.dol':dol,'sys/fst.bin':fst,'sys/apploader.img':bytes(0x20),'ticket.bin':ticket,'tmd.bin':tmd}.items(): write(root/rel,data)
    return hashlib.sha256(dol).hexdigest()


class GameInputTests(unittest.TestCase):
    def setUp(self): self.tmp=tempfile.TemporaryDirectory(); self.root=Path(self.tmp.name)
    def tearDown(self): self.tmp.cleanup()
    def test_iso_magic(self):
        p=write(self.root/'test.ISO',b'SLSEXJ'+bytes(18)+bytes.fromhex('5d1c9ea3')+bytes(4))
        self.assertEqual(g.classify(p),('iso',p)); self.assertEqual(g.image_parts('iso',p),[p]); p.write_bytes(b'bad')
        with self.assertRaises(RuntimeError): g.image_parts('iso',p)
    def test_wbfs_split(self):
        p=write(self.root/'disc.WBFS',b'WBFS'); p1=write(self.root/'DISC.wbf1',b'part'); p2=write(self.root/'disc.wbf2',b'part')
        self.assertEqual(g.classify(p),('wbfs',p)); self.assertEqual(g.image_parts('wbfs',p),[p,p1,p2]); p1.unlink()
        with self.assertRaises(RuntimeError): g.image_parts('wbfs',p)
        with self.assertRaises(RuntimeError): g.classify(p2)
    def test_wbfs_single_and_empty(self):
        p=write(self.root/'disc.wbfs',b'WBFS'); self.assertEqual(g.image_parts('wbfs',p),[p]); write(self.root/'disc.wbf1',b'')
        with self.assertRaises(RuntimeError): g.image_parts('wbfs',p)
    def test_folder_stage(self):
        root=self.root/'disc'/'DATA'; digest=fixture(root); dest=self.root/'new'
        self.assertEqual(g.classify(root.parent),('folder',root)); self.assertEqual(g.classify(root),('folder',root))
        with patch.object(h,'DOL_SHA256',digest):
            expected=g.folder_inventory(root); write(root/'unrelated.exe',b'not staged'); g.stage_folder(root,dest)
            self.assertEqual(set(expected),set(g.folder_inventory(dest)))
            for rel,p in expected.items(): self.assertEqual(h.sha256(p),h.sha256(dest/rel))
            self.assertFalse((dest/'unrelated.exe').exists())
            with self.assertRaises(RuntimeError): g.stage_folder(root,dest)
    def test_bad_folder(self):
        root=self.root/'disc'; digest=fixture(root)
        with self.assertRaises(RuntimeError): g.folder_inventory(root)  # actual production hash rejects fixture
        with patch.object(h,'DOL_SHA256',digest):
            f=root/'files/file0000.dat'; f.write_bytes(b'x')
            with self.assertRaises(RuntimeError): g.folder_inventory(root)
            f.write_bytes(b'abc'); (root/'ticket.bin').unlink()
            with self.assertRaises(RuntimeError): g.folder_inventory(root)
    def test_bad_fst(self):
        root=self.root/'disc'; fixture(root); fst=bytearray((root/'sys/fst.bin').read_bytes())
        struct.pack_into('>I',fst,12*2,0) # duplicate name
        with self.assertRaises(RuntimeError): g.parse_fst(fst)
        fst=bytearray((root/'sys/fst.bin').read_bytes()); fst[1001*12:1001*12+4]=b'../x'
        with self.assertRaises(RuntimeError): g.parse_fst(fst)
    def test_nested_fst(self):
        names=b'dir\0file\0'; fst=struct.pack('>9I',0x01000000,0,3,0x01000000,0,3,4,12,4)+names
        with patch.object(g,'MIN_FILES',1): self.assertEqual(g.parse_fst(fst),{'dir/file':4})
    def test_redirected_companion(self):
        p=write(self.root/'disc.wbfs',b'WBFS'); target=write(self.root/'other',b'x')
        try: (self.root/'disc.wbf1').symlink_to(target)
        except OSError: self.skipTest('Symlinks unavailable')
        with self.assertRaises(RuntimeError): g.image_parts('wbfs',p)
    def test_redirected_folder_asset(self):
        root=self.root/'disc'; digest=fixture(root); f=root/'files/file0000.dat'; f.unlink(); target=write(self.root/'outside',b'abc')
        try: f.symlink_to(target)
        except OSError: self.skipTest('Symlinks unavailable')
        with patch.object(h,'DOL_SHA256',digest),self.assertRaises(RuntimeError): g.folder_inventory(root)
    def test_wrong_ticket(self):
        root=self.root/'disc'; digest=fixture(root); p=root/'ticket.bin'; t=bytearray(p.read_bytes()); t[0x1e3]=ord('P'); p.write_bytes(t)
        with patch.object(h,'DOL_SHA256',digest),self.assertRaises(RuntimeError): g.folder_inventory(root)

if __name__=='__main__': unittest.main(verbosity=2)
