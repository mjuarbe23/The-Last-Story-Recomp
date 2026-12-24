# v0.1.1 installation and upgrade

## Requirements

- 64-bit Windows and a GPU/driver supporting your selected OpenGL or Vulkan
  backend. Only NTSC-U (SLSEXJ) has been tested.
- Your own compatible game input for a first installation. No game download
  is provided by this project.
- At least 24 GiB free for a full local build or 8 GiB for an existing
  installation update. Build duration varies with CPU and storage.
- The Microsoft Visual C++ x64 runtime may be required. Obtain it from
  Microsoft if necessary. No automatic system installation is performed.

## Full setup

Follow the instructions included with the verified full setup package.
Extract it into its own folder; keep Setup.exe, repository, sdk and kit
together. Select an owned ISO, the first WBFS segment (all parts together),
or an extracted DATA folder. Optional CHECK-INPUT.cmd verifies the game
identity and file table without building. Choose a new destination
(default TheLastStory beside setup). Wait until local compilation and DLL
checks complete, then open the new launcher, select your backend and play.
Do not share locally compiled game files or data.

The source repository is *not* the bundled setup. The verified local input
reader/toolchain kit is separate; GitHub source alone cannot extract a disc
or build the game without those dependencies.

## Update an existing v0.1.0 installation

1. Back up important save data separately; close the game and launcher.
2. Extract the update ZIP into its own folder and run UPDATE-v0.1.1.cmd.
3. Enter the existing game folder containing pc-thelaststory and runtime.
4. Select the original verified v0.1.0 setup ZIP/folder if prompted.
5. Wait for the new local Vulkan build and verification; approve promotion.
6. Reopen the launcher. The title should say v0.1.1. Check both backends and
   your existing progress.

No re-extraction is needed. The update preserves the original OpenGL
binary, existing graphics settings, save directories and shader caches.
If a previously applied RC updater left the version label at v0.1.0,
use FIX-LAUNCHER-LABEL.cmd for that verified installation instead of
repeating the local build.

To roll back: close the game and launcher, run ROLLBACK-v0.1.1.cmd and
select the existing installed folder. The previous Vulkan binary and
receipt are restored. Independent matching DLL repairs remain.

## Switching renderers

OpenGL and Vulkan currently use separate NAND save directories:

- OpenGL: `pc-thelaststory/build/nand`
- Vulkan: `pc-thelaststory/build/unified-graphics-r2/nand`

A save created under one API will not appear under the other API.
Returning to the original backend restores access to that backend's saves.
The updater does not merge, move or overwrite save directories.
