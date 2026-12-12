import unittest, tempfile, json
from pathlib import Path
from lean_toolchain import keep, subset, manifest_bytes, digest, candidate_subset, candidate_manifest_bytes, candidate_resources, folder_manifest_bytes, folder_subset
from build_from_dump import verify_kit
from build_helpers import sha256
from portable_sdk import verify_audited_tools

class LeanTests(unittest.TestCase):
    def test_retains_core(self):
        for s in ('offline/clang64/bin/clang++.exe','offline/clang64/bin/clang-22.exe','offline/clang64/bin/libLLVM-22.dll','offline/clang64/bin/libclang-cpp.dll','offline/clang64/bin/ld.lld.exe','offline/clang64/bin/x86_64-w64-mingw32-clang.exe','offline/clang64/x86_64-w64-mingw32/lib/libkernel32.a','offline/clang64/lib/clang/22/lib/windows/libclang_rt.builtins-x86_64.a','offline/clang64/include/windows.h','offline/python/python.exe','offline/cmake/bin/cmake.exe','offline/ninja/ninja.exe','offline/clang64/python/LICENSE.txt'):
            self.assertTrue(keep(s),s)
    def test_excludes_unneeded(self):
        for s in ('aarch64-w64-mingw32/lib/a.a','armv7-w64-mingw32/lib/a.a','arm64ec-w64-mingw32/lib/a.a','i686-w64-mingw32/lib/a.a','bin/i686-w64-mingw32-clang.exe','bin/x86_64-w64-mingw32uwp-clang.exe','bin/cmake.exe','bin/ninja.exe','bin/liblldb.dll','bin/lldb.exe','bin/clangd.exe','python/python.exe','share/cmake-3.31/Modules/x.cmake','lib/clang/22/lib/linux/libclang_rt.a','lib/clang/22/lib/windows/libclang_rt.builtins-i386.a'):
            self.assertFalse(keep('offline/clang64/'+s),s)
    def test_deterministic_and_pinned(self):
        files={'offline/python/python.exe':'1','offline/clang64/bin/lldb.exe':'2'}
        self.assertEqual(subset(files),{'offline/python/python.exe':'1'})
        self.assertEqual(manifest_bytes(files),manifest_bytes(subset(files)))
        self.assertEqual(digest(manifest_bytes(files)),digest(manifest_bytes(dict(reversed(list(files.items()))))))
    def test_verified_lean_kit_rejects_tamper_and_extra(self):
        with tempfile.TemporaryDirectory() as td:
            root=Path(td); resources={}; files={}
            for rel in ('source/SDL3/a','payload/launcher/assets/a','offline/python/a'):
                p=root/rel;p.parent.mkdir(parents=True,exist_ok=True);p.write_text(rel)
                (files if rel.startswith('offline/') else resources)[rel]=sha256(p)
            mf=root/'offline-toolchain-manifest.json';mf.write_bytes(folder_manifest_bytes(files))
            identity={'files':resources,'folder_offline_manifest_sha256':sha256(mf)}
            verify_kit(root,identity)
            extra=root/'offline/python/extra';extra.write_text('extra')
            with self.assertRaises(RuntimeError):verify_kit(root,identity)
            extra.unlink();(root/'offline/python/a').write_text('tampered')
            with self.assertRaises(RuntimeError):verify_kit(root,identity)
    def test_unknown_sdk_tools_rejected(self):
        with tempfile.TemporaryDirectory() as td:
            root=Path(td);(root/'Bin').mkdir();(root/'Bin/glslangValidator.exe').write_bytes(b'not audited')
            with self.assertRaises(RuntimeError):verify_audited_tools(root)
    def test_review_profile(self):
        files={r:'h' for r in ('offline/clang64/.psxrecomp-bin','offline/clang64/bin/mingw32-make.exe','offline/clang64/busybox/bin/busybox.exe','offline/clang64/busybox/LICENSE.txt','offline/clang64/bin/clang++.exe','offline/ninja/ninja.exe')}
        clean=candidate_subset(files)
        self.assertEqual(set(clean),{'offline/clang64/busybox/LICENSE.txt','offline/clang64/bin/clang++.exe','offline/ninja/ninja.exe'})
        self.assertEqual(candidate_manifest_bytes(files),candidate_manifest_bytes(clean))
        resources={'payload/launcher/assets/tls.ico':'1','payload/launcher/assets/controllers/xbox.png':'2','resources/totaldb.dsy':'3'}
        self.assertEqual(set(candidate_resources(resources)),{'payload/launcher/assets/controllers/xbox.png','resources/totaldb.dsy'})
    def test_candidate_verifies_and_rejects_extra(self):
        with tempfile.TemporaryDirectory() as td:
            root=Path(td); resources={}; files={}
            for rel in ('source/SDL3/a','payload/launcher/assets/controllers/a','offline/python/a'):
                p=root/rel;p.parent.mkdir(parents=True,exist_ok=True);p.write_text(rel)
                (files if rel.startswith('offline/') else resources)[rel]=sha256(p)
            mf=root/'offline-toolchain-manifest.json';mf.write_bytes(folder_manifest_bytes(files))
            identity={'files':resources,'folder_offline_manifest_sha256':sha256(mf)}
            verify_kit(root,identity)
            p=root/'source/pc-thelaststory/wiikit/disc.py'; p.parent.mkdir(parents=True); p.write_text('unexpected')
            with self.assertRaises(RuntimeError):verify_kit(root,identity)
if __name__=='__main__':unittest.main()
