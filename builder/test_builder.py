"""Offline fixture checks, not a Windows compilation or gameplay test."""
import hashlib, json, tempfile, unittest, sys
from pathlib import Path
from unittest.mock import patch
import build_from_dump as b
sys.path.insert(0,str(b.ROOT/'launcher'))
import tls_graphics_launch as routing

def write(path,data=b'fixture'):
    path.parent.mkdir(parents=True,exist_ok=True); path.write_bytes(data); return path
class BuilderTests(unittest.TestCase):
    def setUp(self): self.tmp=tempfile.TemporaryDirectory(); self.p=Path(self.tmp.name)
    def tearDown(self): self.tmp.cleanup()
    def test_actual_source(self): self.assertGreater(len(b.verify_source()),200)
    def test_changed_file(self):
        f=write(self.p/'file'); digest=b.sha256(f); f.write_bytes(b'changed')
        with self.assertRaises(RuntimeError): b.checked(self.p,'file',digest)
    def test_traversal(self):
        with self.assertRaises(RuntimeError): b.checked(self.p,'../outside','x')
    def test_link(self):
        f=write(self.p/'target'); link=self.p/'link'; link.symlink_to(f)
        with self.assertRaises(RuntimeError): b.checked(self.p,'link',b.sha256(f))
    def test_sdk_missing(self):
        with self.assertRaises(RuntimeError): b.sdk_tools(self.p)
    def test_sdk_present(self):
        c=write(self.p/'Bin/glslangValidator.exe');write(self.p/'Bin/spirv-val.exe');write(self.p/'Include/vulkan/vulkan.h')
        self.assertEqual(b.sdk_tools(self.p),c)
    def test_local_kit(self):
        manifest={}
        for rel in ('source/SDL3/one','payload/launcher/assets/one','offline/python/one'):
            manifest[rel]=b.sha256(write(self.p/rel))
        f=write(self.p/'offline-toolchain-manifest.json',json.dumps({'files':{k:v for k,v in manifest.items() if k.startswith('offline/')}}).encode())
        identity={'files':{k:v for k,v in manifest.items() if not k.startswith('offline/')},'folder_offline_manifest_sha256':b.sha256(f)}
        b.verify_kit(self.p,identity)
        write(self.p/'offline/python/unexpected')
        with self.assertRaises(RuntimeError): b.verify_kit(self.p,identity)
    def test_receipt_routes(self):
        project=self.p/'pc-thelaststory';exe=write(project/'build/recomp-build/wiiboot.exe');dll=write(project/'build/recomp-build/SDL3.dll');compiler=write(self.p/'glslangValidator.exe');write(project/'tools/shaderlist.txt');m=write(self.p/'manifest');s=write(self.p/'shaders')
        early=b.write_receipt(project,exe,dll,compiler,m,s)
        self.assertEqual(routing.resolve_runtime(project,'OpenGL').executable,exe)
        vk=routing.resolve_runtime(project,'Vulkan');self.assertEqual(vk.executable,early/'wiiboot.exe');self.assertEqual(vk.nand,early/'nand')
        self.assertNotEqual(vk.working_directory,routing.resolve_runtime(project,'OpenGL').working_directory)
        self.assertFalse(json.loads((early/'Early-Integration.json').read_text())['release_validated'])
        vk.executable.write_bytes(b'changed')
        with self.assertRaises(ValueError): routing.resolve_runtime(project,'Vulkan')
        self.assertEqual(routing.resolve_runtime(project,'OpenGL').executable,exe)
    def test_hold_blocks(self):
        project=self.p/'pc-thelaststory';write(project/'build/recomp-build/wiiboot.exe');write(self.p/'DEVELOPMENT-HOLD.txt')
        for api in routing.APIS:
            with self.assertRaises(ValueError): routing.resolve_runtime(project,api)
    def test_destination(self):
        kit=self.p/'kit';kit.mkdir();sdk=self.p/'sdk';sdk.mkdir();dump=self.p/'DATA'; (dump/'sys').mkdir(parents=True); (dump/'files').mkdir(); dest=self.p/'new'
        with patch('build_from_dump.shutil.disk_usage',return_value=type('Disk',(),{'free':32*1024**3})()):
            self.assertEqual(b.validate_destination(dest,dump,kit,sdk),(dest,dump));self.assertFalse(dest.exists())
            with self.assertRaises(RuntimeError): b.validate_destination(kit/'new',dump,kit,sdk)
            dest.mkdir()
            with self.assertRaises(RuntimeError): b.validate_destination(dest,dump,kit,sdk)
            wrong=write(self.p/'disc.wbfs',b'not a WBFS')
            with self.assertRaises(RuntimeError): b.validate_destination(self.p/'new2',wrong,kit,sdk)
if __name__=='__main__': unittest.main(verbosity=2)
