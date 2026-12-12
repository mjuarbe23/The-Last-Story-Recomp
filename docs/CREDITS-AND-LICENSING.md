# Credits and licensing review

## Upstream foundations

- **Samuele Voltan (vs-sr-dev)** — [pc-thelaststory](https://github.com/vs-sr-dev/pc-thelaststory) and [WiiKit](https://github.com/vs-sr-dev/wiikit), the original native static recompilation and runtime foundation. Original MIT license notices are retained verbatim at `source/LICENSE` and `source/wiikit/LICENSE`, and upstream README files are preserved for historical attribution. This enhanced branch is not a claim of original authorship of those projects.
- [Dolphin](https://github.com/dolphin-emu/dolphin) — consulted for GX/TEV, texture cache, EFB/XFB and Vulkan renderer methodology. Dolphin is GPLv2-or-later; code copied or adapted from Dolphin would require compliance with its applicable license. Architectural references alone do not establish whether code was copied. A source comparison and provenance review are outstanding.
- [SMAA](https://github.com/iryoku/smaa) — original copyright and MIT permission notices remain in the vendor shader and lookup texture headers.
- AMD GPUOpen FidelityFX CAS/FSR — algorithm references in the shared utility shader header; confirm exact upstream versions and applicable notices before publishing.
- SDL3, Vulkan SDK, Clang/LLVM, CMake, Ninja, Python/Tk and optional Python dependencies — required or used during development; this candidate does not redistribute their binaries. Each dependency must be reviewed separately for a future bundled installer.

The Last Story and associated characters, art, game data and trademarks belong to their respective owners. This is an unofficial fan project. No game distribution rights are claimed.

## Outstanding release checks

- Confirm ownership and licensing of new/modified code; review Dolphin-derived sections and FidelityFX notices. Do not apply a blanket MIT license to the enhanced branch before completing this step.
- Review generated TEV shader packs, register captures, hook metadata and the embedded raster-glyph header for redistribution rights and provenance. No entire guest translation units or game executable are included. Generated shader arrays are part of the renderer source, not game binaries.
- Confirm rights to the launcher cover-derived artwork/icon and controller photography. The art files are excluded; controller credit notices and hotspot data remain for review.
- Review the current builder's locally supplied dependencies and resources, including Wii-specific resources, separately. Do not distribute bundled executables or console keys from the historical kit.
- Obtain appropriate licensing advice if uncertainty remains. A private repository is not a substitute for rights clearance.

The existing MIT notices apply to their original covered works. See ../LICENSING.md for the GPL-3.0-or-later grant for project-owned contributions. Third-party licenses remain applicable. Historical audit items above are not a certification of clearance.

## Updated Dolphin evidence
See [the byte-level resource and source comparison](DOLPHIN-PROVENANCE.md) and the original [font license](third-party/dolphin/font-licenses.txt). This supersedes the earlier unknown-origin assessment; the remaining license scope review is not complete.
