# The Last Story: Recompiled

An unofficial enhanced Windows PC port of **The Last Story** (Wii), built on Samuele Voltan's [pc-thelaststory](https://github.com/vs-sr-dev/pc-thelaststory) and [WiiKit](https://github.com/vs-sr-dev/wiikit). This project extends their static-recompilation work with graphics improvements, a native Vulkan rendering backend and a configurable launcher.

**Status: v0.1.0 Early Access — extracted-folder-only candidate.** See [current installation and licensing status](docs/EXTRACTED-FOLDER-RELEASE.md).

[Current release and licensing status](docs/RELEASE-STATUS-v0.1.0.md). Historical R2 notes describe the earlier tested baseline.

## Current features

| Feature | Status |
|---|---|
| Native PC static recompilation | Original OpenGL playtesting baseline |
| OpenGL and Vulkan | Both selectable in one Field Notes launcher; Vulkan experimental |
| Internal resolution | 1×–6× controls; full Vulkan coverage still under test |
| Texture filtering and anisotropic filtering | Controls implemented |
| MSAA, FXAA, SMAA | Implemented; Vulkan visual parity pending |
| CAS and FSR 1 spatial upscaling | Implemented; not frame generation |
| Enhanced bloom, fog and depth of field | Implemented; visual parity pending |
| Character self-shadowing and SSAO | Implemented; visual parity pending |
| THP video ghosting protection | Hook and call order verified in compiled R2; full visual test pending |
| Persistent Vulkan shader and pipeline caches | Implemented; observed in R2 gameplay |
| Controller and keyboard configuration, audio, save backups | Existing launcher features |

OpenGL remains the default and its known-good executable is preserved in the developer's main installation. Vulkan uses an experimental R2 executable and separate save data. Switching APIs must not invalidate the other API's cache or silently overwrite saves.

## Does it support 60 FPS?

The original 30 FPS timing is the current target. **Native 60 FPS is planned, not implemented.** We will investigate game timing rather than simply reuse an imperfect Dolphin frame-rate patch. If native 60 FPS cannot preserve gameplay, animation and cutscene synchronization, optional frame interpolation from 30 to 60 presented FPS is an alternative research goal. Interpolation is not native 60 FPS. Neither feature is included in R2.

## Development progress

R2 was compiled on Windows and completed a 14-minute, 38-second Vulkan test at 4× internal resolution and 4× MSAA before a normal user-initiated exit. The session reported 25,236 frames, 28,331 submissions, zero failed submissions, zero dropped batches and zero unresolved shader captures. This is a limited run, not a guarantee of stability or enhancement correctness across the game or GPU vendors.

See [roadmap](docs/ROADMAP.md), [build status](docs/BUILD-STATUS.md), [credits and licensing](docs/CREDITS-AND-LICENSING.md) and [snapshot verification](docs/verification.md).

## Bring your own game

The original game belongs to its respective rights holders. This project is not affiliated with or endorsed by them. No original game image, extracted game assets, generated guest executable, save data, console keys or game downloads are provided. The current development builder builds from the user's own compatible game dump and locally supplied prerequisites. The current tested local target is NTSC-U (SLSEXJ); additional region support is not promised. This edition accepts only already-extracted NTSC-U Wii DATA folders. Earlier private multi-format builds were tested on Windows; direct image support is removed from this edition. OpenGL and Vulkan Chapter 1 startup and one visual comparison passed; broader testing and real split-WBFS remain pending.

## Source tree

- `source/` — WiiKit runtime, static recompilation toolkit and game-specific tooling; R2 renderer source preserved verbatim.
- `shaders/` — existing Vulkan GLSL source inputs.
- `launcher/` — single-launcher R2 Python source; game artwork omitted from this archive.
- `enhancement-regression/`, `offline-tests/` — source checks and selected regression tests.
- `builder/` — current R2 offline source builder, with unified native compilation, shader checks, launcher staging and opt-in desktop shortcut. See [builder instructions](builder/README.md). Fresh ISO, WBFS and extracted-folder compilation reported successful; first-launch save guard corrected and both backends reached Chapter 1. Private portable Setup.exe was assembled by the owner; a lean x64-only candidate is available. The R2 lean installer and launcher update passed Windows installation and Vulkan Chapter 1 startup. The extracted-folder-only v0.1.0 candidate completed a fresh Windows build.
- `docs/` — status, release gates, licensing and source provenance.

This source repository does not contain the self-contained dependency kit or a game installation. Do not upload your working game folder, builder binaries or diagnostics to the source tree.

Private portable setup candidate: see [assembly instructions](docs/PORTABLE-SETUP.md). Do not upload the assembled dependency bundle or local game installation.

The owner reported a successful Windows installation from the timestamp-corrected lean package. The launcher changes and the extracted-folder-only Windows compilation have been tested. Clean-PC and remaining redistribution checks are not certified.

## v0.1.0 private review candidate
The owner verified the previous lean Windows build and Vulkan Chapter 1 startup. This candidate removes game-derived launcher artwork, removes unused tool binaries, updates version labels and removes disc-image decryption. The owner reported successful Windows compilation of the extracted-folder edition. See [release audit](docs/RELEASE-AUDIT-v0.1.0.md). Not cleared for redistribution.

## Required Windows runtime

Install the latest supported **Microsoft Visual C++ v14 Redistributable (x64)** before running Setup.exe, if it is not already installed. The bundled Vulkan shader tools require this runtime. Download it directly from [Microsoft](https://aka.ms/vc14/vc_redist.x64.exe); see the [official download documentation](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist/). The game builder itself performs no automatic downloads or system-wide dependency installation. Once prerequisites are installed, recompilation is offline.

See [Dolphin provenance comparison](docs/DOLPHIN-PROVENANCE.md).

## License

Project-owned contributions: GPL-3.0-or-later. Original upstream and third-party notices remain in place. See [LICENSING.md](LICENSING.md).

## Support My Work

My projects will always be free. If you enjoy my
work and would like to buy me a coffee, I would
greatly appreciate it!

[![Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/coolhardy100)
