import tempfile, unittest, shutil, sys
from pathlib import Path
from portable_sdk import stage_sdk, verify_sdk, stage_runtime_sdk
from assemble_portable_setup import safe_output, copy_verified
from build_helpers import sha256
from build_from_dump import write_receipt
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"launcher"))
from tls_graphics_launch import resolve_runtime

class PortableTests(unittest.TestCase):
    def setUp(self):
        self.t=tempfile.TemporaryDirectory(); self.addCleanup(self.t.cleanup)
        self.p=Path(self.t.name); self.sdk=self.p/'original';self.kit=self.p/'kit';self.repo=self.p/'repo';self.kit.mkdir();self.repo.mkdir()
        for name in ('Bin/glslangValidator.exe','Bin/spirv-val.exe','Bin/msvcp140.dll','Bin/dependency.dll','Bin/unrelated.exe','Include/vulkan/vulkan.h','Include/vk_video/video.h','Include/SDL2/unused.h','LICENSE.txt'):
            p=self.sdk/name;p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes(name.encode())
    def test_sdk_stage(self):
        out=self.p/'portable';stage_sdk(self.sdk,out);verify_sdk(out)
        self.assertFalse((out/'Bin/unrelated.exe').exists());self.assertTrue((out/'LICENSE.txt').exists());self.assertTrue((out/'Bin/msvcp140.dll').exists());self.assertFalse((out/'Bin/dependency.dll').exists());self.assertFalse((out/'Include/SDL2').exists());self.assertTrue((out/'Include/vk_video/video.h').exists())
        self.assertTrue((self.sdk/'Bin/unrelated.exe').exists())
    def test_sdk_tamper(self):
        out=self.p/'portable';stage_sdk(self.sdk,out);(out/'Bin/glslangValidator.exe').write_bytes(b'changed')
        with self.assertRaises(RuntimeError):verify_sdk(out)
    def test_sdk_extra(self):
        out=self.p/'portable';stage_sdk(self.sdk,out);(out/'Bin/unlisted.dll').write_bytes(b'extra')
        with self.assertRaises(RuntimeError):verify_sdk(out)
    def test_runtime_stage(self):
        out=self.p/'runtime';p=stage_runtime_sdk(self.sdk,out);self.assertEqual(sha256(p),sha256(self.sdk/'Bin/glslangValidator.exe'))
        self.assertFalse((out/'Include').exists());self.assertFalse((out/'Bin/unrelated.exe').exists())
    def test_runtime_receipt_independent_of_setup(self):
        dest=self.p/'game'; project=dest/'pc-thelaststory'
        compiler=stage_runtime_sdk(self.sdk,dest/'runtime/shader-tools')
        def write(p):
            p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes(p.name.encode());return p
        exe=write(project/'build/recomp-build/wiiboot.exe');dll=write(project/'build/recomp-build/SDL3.dll')
        write(project/'tools/shaderlist.txt');m=write(dest/'source-manifest');s=write(dest/'shader-manifest')
        write_receipt(project,exe,dll,compiler,m,s)
        shutil.rmtree(self.sdk)
        self.assertEqual(resolve_runtime(project,'Vulkan').compiler,compiler)
        self.assertEqual(resolve_runtime(project,'OpenGL').executable,exe)
    def test_new_output(self):
        self.assertEqual(safe_output(self.p/'new',self.kit,self.sdk,self.repo),self.p/'new')
        for d in (self.kit/'new',self.repo/'new',self.sdk/'new',self.kit,self.p):
            with self.assertRaises(RuntimeError):safe_output(d,self.kit,self.sdk,self.repo)
    def test_copy_pinned_only(self):
        (self.kit/'required').write_bytes(b'allowed');(self.kit/'old_setup.exe').write_bytes(b'old')
        out=self.p/'copy';copy_verified(self.kit,out,{'required':sha256(self.kit/'required')})
        self.assertEqual(list(out.iterdir()),[out/'required'])
    def test_copy_refuses_changed(self):
        (self.kit/'required').write_bytes(b'changed')
        with self.assertRaises(RuntimeError):copy_verified(self.kit,self.p/'copy',{'required':'bad'})
if __name__=='__main__':unittest.main()
