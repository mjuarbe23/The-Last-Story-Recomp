# The Last Story: Recompiled v0.1.0 — redistribution evidence supplement

**Review date:** 2026-12-11. **Scope:** exact local private review ZIP. This is a technical evidence report, not a legal clearance or a new installer. Existing source and installer unchanged. Archive SHA-256: `02b5dfdd275ecb31ebaa8e5adbd0d1b96078e4198e4052068f4abfd289527cd1`. Inspected inventory: 11,958 files.

## Newly established findings

| Component | Evidence and action |
|---|---|
| WiiKit disc reader | The upstream MIT project has a public `disc.py` at repository root. Local reader documentation, format layout and extraction logic correspond to that project; historical project records identify local WBFS split and safety changes. Compare the complete local file to the exact upstream revision, document modifications, retain MIT notice; review embedded decryption material separately before release. |
| Signature matching | `source/tools/sigmatch.py` includes a Python implementation explicitly attributed to Dolphin’s `HashSignatureDB::ComputeCodeChecksum`. This same implementation is visible in original pc-thelaststory's public file. Its presence establishes algorithm dependency, not proof of verbatim GPL copying. Review upstream C++ implementation and retain applicable notices. |
| Dolphin data | All four local hashes independently recalculated below. Official upstream pages list matching filenames and approximate font/DSP sizes. Previous published third-party hash matches and DSP checksum evidence support replacement provenance, but exact authoritative binary comparison is still outstanding. |
| Symbol database | Dolphin documents totaldb.dsy as a developer symbol database. Our builder actually runs sigmatch.py with it; names.py consumes the result, and generated code/hook verification depends on symbol names. Do not simply delete it. Obtain verified upstream copy and establish applicable terms. |
| SMAA | Three local vendor headers contain full author and permission notices. Keep them. Upstream SMAA is MIT-style licensed. |
| FSR 1 | video.cpp includes AMD 2021 attribution; upstream license is MIT. Include full applicable AMD notice, not just one source comment. Verify CAS separately. |
| Precache glyphs | tls_precache_font.hpp contains compressed raster glyph tiles, not a TTF. Prior development notes identify the intended face as Inter (OFL 1.1); actual font version and generation command are not established. Record provenance or regenerate from a verified OFL source with the original generation tool, without changing rendering code. |
| Vulkan SDK | Located exact tagged licenses for glslang, SPIRV-Tools, SPIRV-Headers and Vulkan-Headers at vulkan-sdk-1.4.309.0. Include their full applicable texts and per-component notices; a link alone does not satisfy all redistribution requirements. |
| MinGW utilities | gendef.exe and widl.exe remain in kit/offline/clang64/bin. The former is GPL-3+; upstream widl is Wine-derived LGPL code. No explicit invocation found in builder/source. Candidates for omission after clean build, or retain and fulfill applicable corresponding-source requirements. Do not remove toolchain components solely on filename. |
| Windows shader dependencies | PE import tables of both SDK executables show MSVCP140.dll, VCRUNTIME140.dll, VCRUNTIME140_1.dll. Python directory has the two VCRUNTIME DLLs, but no MSVCP140.dll anywhere in package. Shader tools may use installed runtimes on the developer PC. Require clean-PC preflight and licensed redistribution or equivalent verified shader tool build; no silent system installation. |
| Generated shaders | shaderlist.txt explicitly contains GX register state only; sampled generated GLSL is host rendering code. This does not establish all generated headers, captures and code are clear. Preserve current implementation pending source review. |

## Exact local resource fingerprints

| Path | Bytes | SHA-256 |
|---|---:|---|
| `kit/offline/fonts/font_western.bin` | 6,478 | `4ad991be2b0aa305f09b90a79fc50f57833b30b008890b5ef1336cc3d9d0bae0` |
| `kit/offline/fonts/font_japanese.bin` | 259,626 | `38f9f59d505bc4e2d86b0196706195f33ad72b7fe9d029cf263072cde19d044f` |
| `kit/offline/fonts/dsp_coef.bin` | 4,096 | `d7741279c2e8ec5c5fb318f8fbdd6de6bf583520d288e836a5383233a4238179` |
| `kit/resources/totaldb.dsy` | 1,434,668 | `09fb4a167946dbdfee5890c0f027e40b3eacbb6cc5ee9184adeb9d1a81c2c0aa` |
| `kit/source/pc-thelaststory/wiikit/disc.py` | 18,742 | `ae92e545104b688c8e278fe940dda2401104264adadc067bf3247fe1c06020f0` |

## Upstream evidence (verified accessible pages)

- WiiKit reader: https://github.com/vs-sr-dev/wiikit/blob/main/disc.py
- WiiKit: https://github.com/vs-sr-dev/wiikit
- Upstream signature matching: https://github.com/vs-sr-dev/pc-thelaststory/blob/main/tools/sigmatch.py
- Dolphin resources: https://github.com/dolphin-emu/dolphin/tree/master/Data/Sys/GC
- Dolphin symbol database: https://github.com/dolphin-emu/dolphin/blob/master/Data/Sys/totaldb.dsy
- Dolphin license and redistribution: https://dolphin-emu.org/docs/faq/
- Inter: https://github.com/rsms/inter/blob/master/LICENSE.txt
- SMAA: https://github.com/iryoku/smaa
- FSR: https://github.com/GPUOpen-Effects/FidelityFX-FSR/blob/master/license.txt
- glslang: https://github.com/KhronosGroup/glslang/blob/vulkan-sdk-1.4.309.0/LICENSE.txt
- SPIRV-Tools: https://github.com/KhronosGroup/SPIRV-Tools/blob/vulkan-sdk-1.4.309.0/LICENSE
- SPIRV-Headers: https://github.com/KhronosGroup/SPIRV-Headers/blob/vulkan-sdk-1.4.309.0/LICENSE
- Vulkan-Headers: https://github.com/KhronosGroup/Vulkan-Headers/blob/vulkan-sdk-1.4.309.0/LICENSE.md
- MinGW license inventory: https://github.com/mingw-w64/mingw-w64/blob/master/COPYING.MinGW-w64/COPYING.MinGW-w64.txt
- MinGW source copyright breakdown: https://sources.debian.org/src/mingw-w64/12.0.0-5/debian/copyright
- Microsoft runtime redistribution: https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files

## Remaining evidence needed

Direct binary retrieval from official GitHub raw URLs, GitHub contents API, and container download failed. Browser-accessible official Dolphin source ZIP would permit local byte comparisons of all four resources and systematic comparison of relevant renderer code. A current snapshot can verify matching contents; a mismatch requires historical revision identification, not automatic rejection. The exact historical upstream WiiKit revision and remaining toolchain provenance and complete notices also need review. No public redistribution approval is implied. Keep the validated lean installer and private GitHub repository unchanged.
