# Snapshot verification

- 651 archived R2 package hashes checked. Source and shader manifest digests match the staged R2 build receipt.
- Included source files are exact copies; no renderer edits.
- Python syntax parsed for all included Python files.
- Offline tests below are not a Windows build or GPU parity test.

- shared_efb_geometry_test: PASS — PASS 2027520 native-to-physical pixel/sample checks across scales 1..6
- pe_factor_test: PASS — PASS: 1056 single-source PE factor/mask/subtract/logic cases
- utility_plan_test: PASS — PASS 2880 utility configurations and 4929 SMAA boundary coordinates
- scene_guard_test: PASS — PASS: three-XFB THP window, retrigger, SSAO camera threshold, exact HUD boundary, clear count, one composite, late redraw and THP protection
- shader_disk_cache_test: PASS — PASS disk cache exact identity, compiler/stage/source invalidation, checksum corruption, collision and invalid module rejection
- pipeline_disk_cache_test: PASS — PASS: pipeline header, driver separation, checksum corruption, bounds, replacement, fallback and retrieval
- SPIR-V structural audit: PASS — PASS: 176 shipped SPIR-V modules structurally audited only (no SDK validation)

## Excluded by privacy scan
No additional files flagged.

## Current R2 builder verification

- 10 fixture tests passed: source integrity, changed input, path traversal, filesystem link, SDK presence/absence, local dependency inventory, separate API routing, corrupted Vulkan executable, development hold and safe destination.
- 20,444 offline toolchain archive hashes and 118 local resource archive hashes verified against the archived dependency kit. The kit itself is not redistributed.
- All source, shader, launcher and original enhancement-regression files remain byte-identical to the prior R2 source snapshot.
- Golden enhancement and 176 shipped SPIR-V structural checks rerun; 88 fragment output equivalence audit passed.
- Fresh Windows compilation, SDK execution, installer UI and gameplay not verified for the updated builder.

## R2 multi-format input verification (this snapshot)

- 20 builder and input fixture tests passed, including extracted-folder copying, FST path validation, incorrect DOL, missing assets, wrong ticket, split companion gaps, symlink rejection, source integrity and runtime routing.
- Optional integration test `builder/test_disc_reader.py` passed against the SHA-256-pinned disc reader recovered from the private kit. Synthetic encrypted Wii data was read using the actual reader with a test AES backend. ISO, standalone WBFS and split WBFS produced identical SHA-256 inventories of 1,009 files. Staging the extracted folder produced the same inventory. Original images remained unchanged; a missing final WBFS companion was rejected.
- Production disc fingerprint unchanged; synthetic fixture tests substitute a test-only DOL hash. These tests do not use a real game dump.
- All renderer, launcher and shader files compared byte-for-byte to the preceding R2 archive. No changes.
- Windows GUI, real USB Loader GX dumps, real Dolphin/WiiKit extracted folders and complete fresh builds from all input formats still require validation. Public self-contained Setup.exe and dependency redistribution review are not complete.

## R2 first-launch save fix

- Developer reported completed ISO and WBFS source builds. First launch was blocked by the old save guard.
- Updated only the launcher NAND backup module and added nine regression tests; all 29 builder/validation tests passed. Existing save SHA-256 verification remains active. Missing live saves with prior backup evidence are rejected. Without prior evidence, absence is treated as an unsaved game; the launcher cannot distinguish an unrecorded lost save from a never-created one.
- No renderer, shader or native executable changes. Windows first launch and game-generated save creation require retest.

## Private portable setup candidate

- Developer reported real ISO, WBFS and extracted-folder compilation. Both OpenGL and Vulkan reached Chapter 1 after the first-launch fix; one gameplay scene was visually compared, not full-game parity.
- 37 automated fixture tests passed, including eight new portable setup tests: selected SDK input staging, modified/unlisted SDK file rejection, runtime compiler copy, independent Vulkan receipt resolution after removing the source SDK, output overlap checks, exact pinned-copy scope and modified-input rejection.
- Source manifest verifies 289 files. All existing renderer, shader, launcher, enhancement regression and offline test files are byte-identical to the fixed R2 baseline.
- The native setup executable is compiled locally during Windows assembly. No Windows assembly, actual copied SDK smoke test, clean-machine game build or public redistribution clearance is claimed here.
