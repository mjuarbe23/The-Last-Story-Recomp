# v0.1.0 release-preparation audit — PRIVATE REVIEW CANDIDATE

Basis: owner-supplied TLS_R2_Private_Portable_Setup_Lean_Launcher_Update(1).zip, SHA-256: 8c634111517d1db055dbff0cb9d85957eed249e6a1293067dbeb9870f2994fcf. Not a legal opinion or permission to redistribute. The previously validated R2 baseline remains unchanged on disk.

## Changes completed
- UI version label v0.1.0, neutral icon and built-in dark banner fallback. No original cover art or screenshot in the new package. SSAO labels and save protection preserved.
- Remove BusyBox executable subtree, GNU Make executable and private `.psxrecomp-bin` marker from candidate profile. Native build invokes CMake with explicit Ninja generator and Windows Clang executable; no explicit use of removed tools observed. Keep existing licenses. No new network or system-install steps.
- Keep existing full and lean manifests accepted for local assembly. New pinned candidate manifest limits dependency inputs. Setup.exe reused byte-for-byte from the owner-tested package, including its old R2 error-caption string. Internal R2 routing/cache/save identifiers deliberately unchanged.
- Keep all source/runtime/shader bytes unchanged outside launcher and builder. No game backup or installed guest build bundled. No claim that an ISO alone is sufficient for a public release until resource licensing is resolved.

## Required resources and remaining provenance gates

| Resource | Evidence | Required before public distribution |
|---|---|---|
| font_western.bin and font_japanese.bin | Sizes 6,478 and 259,626 bytes; upstream pc-thelaststory identifies Dolphin free font alternatives; Dolphin source explicitly distinguishes bundled free fonts from official IPL fonts. | Match exact bytes to a trusted upstream release, identify original font license and source, include complete notices. |
| dsp_coef.bin | 4,096 bytes; Dolphin documents independently written DSP replacements. | Establish exact match and applicable license/source obligations. |
| totaldb.dsy | 1,434,668 bytes; Dolphin documents symbol DB; bundled SHA-1 matches a third-party published Dolphin Sys data inventory (82c7c34cbe8ed9c4a3f5395b2ad040252307fc6c). | Verify trusted release, database origin and redistribution terms; not proof of rights from hash alone. |
| WiiKit disc.py | Required for ISO/WBFS input, pinned local version, absent from GitHub source snapshot. | Review exact source provenance, license and embedded constants before redistribution. Do not publish private reader until cleared. |
| Controller images | Local credits identify CC BY-SA 4.0 and public domain images; cropped/rescaled files supplied. | Match each image with cited original, retain attribution/modification notices and provide modified images under applicable terms. |
| Generated shader packs, captures, raster glyphs, hook data | Existing source includes generated and captured materials; no whole guest executable shipped. | Independently review provenance and rights. |
| Dolphin-referenced renderer | Architecture consultation documented; no complete comparison against pinned upstream tree available here. | Review code provenance and comply with any applicable GPL obligations. Do not apply blanket MIT license. |

Exact local hashes for the four resources and reader: RESOURCE-PROVENANCE.json. Direct official GitHub binary/API retrieval was unavailable in this environment. Do not substitute arbitrary Wii BIOS/ROM dumps. These required inputs have NOT been removed from the private runnable candidate; doing so would stop the current build. For a public artifact either clear these exact inputs or replace them with compatible licensed inputs and validate gameplay.

## Dependency notices and remaining checks

| Component | Local evidence and action |
|---|---|
| LLVM/MinGW | Bundled RetComM pack README says llvm-mingw 20260616 UCRT, pack 1.0.14; licenses present. Verify exact upstream artifacts, pack modifications and all bundled runtimes (including libc++, libunwind, winpthreads, libffi). |
| CMake/Ninja | Pack README says 3.31.12 and 1.13.2; separate binaries require version confirmation. CMake BSD and Ninja Apache 2.0 project notices must be matched to exact release; generic CPack template is not the CMake license. |
| CPython/Tcl/Tk | Runtime includes python313.dll, Python/Tk notices present. Confirm exact patch release and all bundled libraries; Python C runtime DLLs require review of redistribution terms. |
| PyCryptodome | Crypto package present; distribution metadata/license not located in bundle; confirm installed version and obtain its notices. |
| SDL3 | Explicit SDL3 3.4.20 inputs and compiler pack SDL3 3.4.10 described in pack README; preserve notices and verify both. |
| Vulkan SDK | Two pinned shader executables and headers; SDK registry summary alone is not a complete license bundle. Get precise glslang, SPIRV-Tools, SPIRV-Headers and Vulkan-Headers notices for 1.4.309.0. Clean-PC Microsoft C++ runtime test still needed. |
| GNU Make/BusyBox | Executables omitted from candidate, license texts retained for historical review. Other compiler utilities and their source obligations remain to be audited. |
| FidelityFX / SMAA | Existing code contains upstream attributions; compare exact copied/adapted code and ensure all applicable notices. |

Existing notice copies are consolidated in `third-party-notices/` in the private installer, not represented as complete. No corresponding source for uncertain GPL binaries was fabricated or declared satisfied. Full dependency binary provenance, complete licenses and source availability remain release blockers.

## Reference links
- https://github.com/vs-sr-dev/pc-thelaststory
- https://github.com/vs-sr-dev/wiikit
- https://github.com/dolphin-emu/dolphin/wiki/User-and-Data-Folders
- https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/Core/HW/EXI/EXI_DeviceIPL.cpp
- https://github.com/dolphin-emu/dolphin/tree/master/Data/Sys/GC
- https://github.com/dolphin-emu/dolphin/blob/master/Data/Sys/totaldb.dsy
- https://abdess.github.io/retrobios/emulators/dolphin/ (third-party inventory, not licensing authority)
- https://github.com/mstorsjo/llvm-mingw/releases/tag/20260616
- https://llvm.org/docs/DeveloperPolicy.html
- https://github.com/Kitware/CMake
- https://github.com/ninja-build/ninja
- https://github.com/KhronosGroup/glslang/blob/main/LICENSE.txt
- https://github.com/KhronosGroup/SPIRV-Tools/blob/main/LICENSE
- https://github.com/KhronosGroup/Vulkan-Headers
- https://www.gnu.org/licenses/gpl-faq.html

## Test gates
1. Owner only: extract to a new folder, run Setup.exe and install to a new destination outside existing installs. Verify both backends, shortcut, first-launch and save/reload. Confirm both original and enhanced rendering; test real split WBFS if available.
2. Only after rights/provenance and clean-PC dependency/security review: test on NVIDIA RTX 5070, no elevation or automatic downloads. Clean-PC build and runtime not established by Linux-side fixtures.
3. Keep GitHub private and draft release unpublished. Do not attach this private bundle.
