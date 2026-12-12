## v0.1.0 — extracted-folder-only review

- Removed direct disc image reading, Wii decryption material, and unused PyCryptodome runtime.
- Retained the original extracted-folder validation, both renderers, and license evidence.
- Included reconstructed TEV source. Windows test required.

## v0.1.0 — licensing evidence update (private)

- Verified Dolphin resource origins and DSP reproduction. Included full GPL text, font notices, dependency fingerprints and VC++ prerequisite.
- No runtime, renderer or installer functionality changes. Public redistribution clearance remains incomplete.

## v0.1.0 private review candidate

- Version labels, neutral launcher art fallback and original geometric icon.
- Separate dependency profile excludes BusyBox binaries, GNU Make and local path marker.
- Existing R2 renderer, save routing and input formats unchanged.
- Resource provenance inventory and release audit; public redistribution remains blocked.

# Development changelog

## R2 — December 11, 2026 (private development)

- Native Vulkan renderer integrated into the existing launcher, with the original OpenGL executable preserved.
- Resolution-aware EFB allocation budget corrected the observed R1 memory-limit shutdown; longer-term cache reclamation remains open.
- Session export includes renderer diagnostics. Existing Vulkan shader and pipeline caches migrated into the developer's main installation.
- Original enhancement sources and THP guard preserved; all SDK build steps completed on Windows. Limited R2 gameplay run ended normally after 14m 38s.
- This cleaned snapshot excludes personal paths, runtime data and distributable binaries. It is not a public release and does not claim full compatibility.

## R2 repository preparation — current builder

- Replaced historical builder-reference with a current R2 source-build orchestrator.
- Added explicit local dependency and source integrity gates; one unified executable and launcher, with separate Vulkan saves and caches.
- Browser-only GitHub upload instructions. Fresh Windows builder test and public licensing review pending.

## R2 multi-format builder

- Added ISO, direct WBFS (including split backups), and extracted DATA folder selection.
- Added read-only backup preflight, FST and extracted file-size validation, and safe staging into a new installation.
- Renderer, shader and launcher runtime source unchanged. Actual Windows installs from all three formats remain a release gate.

## R2 first-launch save fix

- Allow an unsaved NAND to launch without a pre-existing savedata.dat. Snapshot the NAND without inventing a save.
- Preserve verified save backups and block missing live saves when prior backup evidence exists.
- ISO and WBFS source builds reported complete; fresh launch and save creation retest pending.
- 29 offline fixture tests passed; renderer and shader inputs unchanged.

## R2 private portable setup candidate
- Added local, manifest-verified portable setup assembly and native Setup.exe source.
- Bundled setup shows only game backup and destination; dependency paths are fixed to adjacent local package folders.
- Bundled installs stage local runtime shader tools instead of retaining a dependency on the original SDK path.
- Preserved the validated R2 renderer, shaders, launcher and save fix.
- Private only; redistribution/provenance, Windows packaging and clean-machine tests remain pending.

## R2 lean portable setup candidate

- Pinned x64-only toolchain subset; removed non-x64 targets, Linux compiler runtimes, duplicate CMake/Ninja, debugger and developer-only tools.
- Audited Vulkan 1.4.309.0 shader tool selection; removed unrelated SDK DLLs and headers.
- Retained all R2 renderer, launcher and game input source unchanged; Windows compilation and clean-machine VC runtime tests remain required.

## R2 lean setup — launcher UI cleanup

- Simplified overview copy and graphics labels; widened the SSAO selector.
- SSAO choices: Off, On, Scene Mask (For debugging). Legacy labels migrate without changing runtime modes.
- Retained timestamp-corrected lean dependency profile and unchanged renderer inputs. Owner reported successful previous lean Windows build; revised launcher package still needs Windows retest.
