# Dolphin upstream comparison — v0.1.0

Basis: owner-supplied Dolphin source archive `dolphin-master.zip`, archive SHA-256 `4f135b504fc94aaa82d4b5cf4a20156d5cd8ffc76c66e6f0b4e8a4e8935a32e8`, ZIP comment identifying commit `cfa6508ddd165946d6b75140d314aace21ae35db`. Upstream tree: https://github.com/dolphin-emu/dolphin/tree/cfa6508ddd165946d6b75140d314aace21ae35db. Comparison against exact private review installer SHA-256 `02b5dfdd275ecb31ebaa8e5adbd0d1b96078e4198e4052068f4abfd289527cd1`. The ZIP comment is a commit identifier, not independent authentication of every upstream claim.

## Resource verification

All four files were compared byte for byte, not only by name or size.

| Local path | Upstream path | Bytes | SHA-256 | Licensing evidence |
|---|---|---:|---|---|
| `kit/offline/fonts/font_western.bin` | `Data/Sys/GC/font_western.bin` | 6478 | `4ad991be2b0aa305f09b90a79fc50f57833b30b008890b5ef1336cc3d9d0bae0` | Apache-2.0; upstream font-licenses.txt |
| `kit/offline/fonts/font_japanese.bin` | `Data/Sys/GC/font_japanese.bin` | 259626 | `38f9f59d505bc4e2d86b0196706195f33ad72b7fe9d029cf263072cde19d044f` | Apache-2.0; upstream font-licenses.txt |
| `kit/offline/fonts/dsp_coef.bin` | `Data/Sys/GC/dsp_coef.bin` | 4096 | `d7741279c2e8ec5c5fb318f8fbdd6de6bf583520d288e836a5383233a4238179` | Dolphin project GPL-2.0-or-later baseline; retain generator and credits, confirm file-specific terms |
| `kit/resources/totaldb.dsy` | `Data/Sys/totaldb.dsy` | 1434668 | `09fb4a167946dbdfee5890c0f027e40b3eacbb6cc5ee9184adeb9d1a81c2c0aa` | Dolphin project GPL-2.0-or-later baseline; no separate grant found; database provenance and corresponding-source obligations still require review |

The supplied Dolphin font notice explicitly attributes the two replacement fonts to Droid Sans (Google, 2006–2014) under Apache 2.0. Preserve the complete notice. The supplied DSP history identifies the replacement coefficient revision; running `generate_coefs.py` using local NumPy reproduced the 4,096-byte bundled coefficient file exactly. The generation script and DSP history are retained alongside the licensing evidence. This establishes reproducible replacement provenance, not a Nintendo ROM dump. The symbol database is identical to the Dolphin snapshot; no independent file-specific license grant or full original database input provenance was found in the inspected material. Do not assume that matching an upstream binary automatically resolves all redistribution conditions.

## Source comparison

A screening comparison of 84 project C/C++ implementation/header files against 2,058 Dolphin Source/Core C/C++ files found no shared runs of 12 consecutive substantive lines after removing comments, whitespace, include directives and short lines. Generated SPIR-V, font and SMAA lookup data were excluded. This is a limited exact-match screen; it does not exclude translated, reformatted, structurally adapted or historically copied code.

`source/tools/sigmatch.py:checksum` explicitly credits Dolphin. Side-by-side comparison with `Source/Core/Core/PowerPC/SignatureDB/SignatureDB.cpp:HashSignatureDB::ComputeCodeChecksum` shows matching opcode selection cases, masks, rotation and XOR sequence in a Python translation. Treat it conservatively as a potential GPL-covered adaptation rather than relying on the inherited MIT notice alone. Preserve both upstream attributions, review licensing scope and ensure corresponding source is available for applicable GPL-covered material before public distribution. Do not unilaterally relicense the entire project. The graphics backend code is unchanged.

## Remaining specific gates

- Determine appropriate licensing scope for the checksum translation and any other adaptations; review especially AX, GX/TEV and hardware routines with Dolphin references. Confirm the data-specific terms for totaldb.dsy and exact corresponding-source requirements.
- Finish the exact modified WiiKit reader comparison and review embedded decryption material and generated code/assets.
- Complete full toolchain notices and applicable source obligations, including remaining MinGW utilities, exact Vulkan component texts, PyCryptodome, AMD CAS/FSR, raster glyph provenance and artwork attribution. Preserve existing MIT notices.
- Document the Visual C++ x64 prerequisite; test on a clean Windows machine with that prerequisite and supported GPU drivers. Do not bundle additional Microsoft runtime files or silently install them.

No public redistribution clearance or new Windows build is claimed. This is a documentation-only update; the private installer remains unchanged.
