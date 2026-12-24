# The Last Story: Recompiled — v0.1.1

An unofficial native Windows PC recompilation of The Last Story (Wii),
built on Samuele Voltan's [pc-thelaststory](https://github.com/vs-sr-dev/pc-thelaststory)
and [WiiKit](https://github.com/vs-sr-dev/wiikit). This project does not
include the original game. Use your own compatible NTSC-U (SLSEXJ) game
data. The project is not affiliated with the original rights holders.

## What's new in v0.1.1

- Integrated the tested 6R Vulkan optimization and stability work.
- Preserved the independent baseline OpenGL renderer and original 30 FPS
  game timing.
- Native installer and existing-installation updater, with the missing
  runtime DLL repair integrated.
- Full local setup supports ISO, WBFS (including split WBFS), and extracted
  DATA folders. The privately supplied image reader and toolchain are not
  contained in this GitHub source tree.
- Launcher version is derived from the installed release receipt; the
  updated launcher displays v0.1.1.
- Existing installations can be upgraded without extracting the game again
  or overwriting the OpenGL executable, NAND save directories, settings
  or shader caches.

## Installation and upgrade

Two release-package types are intended for v0.1.1:

| Package | Use it when |
| --- | --- |
| Full setup | Installing for the first time; build both APIs locally from your own compatible NTSC-U backup |
| Update | You have a working v0.1.0 installation; retain the original verified v0.1.0 setup ZIP or extracted kit for the local compiler |

See [installation and upgrade instructions](INSTALLATION.md). The download
assets are separate from the source repository. No game image, installed
game, compiled guest executable, console keys, or private setup kit should
be committed to this repository.

## Known limitations

- **Save files are currently separate for OpenGL and Vulkan.** Switching
  back to the original renderer restores access to that renderer's saved
  progress. Shared saves are planned for a later version.
- Vulkan remains experimental and stutter can still occur, particularly
  during first-use shader/pipeline work and demanding battles.
- OpenGL rendering problems have been reported on some systems (including
  some Intel/Proton setups). Vulkan may work on those systems; this is not
  a guarantee of compatibility.
- Windows x64 and NTSC-U are the tested release targets. PAL, Linux/Proton,
  Steam Deck, native 60 FPS and DX12 are not confirmed supported.
- The Microsoft Visual C++ x64 runtime may be needed; the installer does
  not silently install system software. There is no automatic updater.
- No claim of full-game or all-GPU validation.

## Source layout

- `source/`: original R2 baseline/runtime sources used by the OpenGL build.
- `release6r/candidate/`: the exact 507-file frozen 6R Vulkan source
  candidate used by the v0.1.1 full setup and updater.
- `release6r/build_fix.py`: local Vulkan build and fresh-install coordinator.
- `builder/`: verified local source build, image/folder preflight and loader
  staging, runtime dependency repair, setup UI and host regression tests.
- `launcher/`: the release-aware launcher and controls/graphics settings.
- `updater/`: exact updater scripts and a source-only packaging helper.
  See [updater build instructions](updater/BUILD.md).
- `shaders/`, `enhancement-regression/`, `offline-tests/`: baseline shader
  sources and regression tools.
- `docs/`: current release notes, known limitations, attribution and
  historical provenance records.

Relevant links: [release notes](docs/RELEASE-NOTES-v0.1.1.md),
[credits](docs/CREDITS-AND-LICENSING.md),
[licensing](LICENSING.md), [current source release status](docs/RELEASE-STATUS-v0.1.1.md),
[roadmap](docs/ROADMAP.md).

For a bug report, include version, renderer, OS/driver/GPU, reproduction steps
and redacted relevant diagnostics. Do not attach your game data, keys, saves
or extracted guest source.
