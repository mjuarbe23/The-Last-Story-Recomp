# The Last Story: Recompiled — v0.1.1

## What's new

- Native Vulkan performance and stability improvements from the frozen 6R
  optimization cycle. Improved pipeline reuse and scheduling behavior;
  remaining shader/pipeline stutter is acknowledged.
- OpenGL remains available as a separate baseline renderer.
- Full local setup supports ISO, WBFS (including split WBFS), and extracted
  game folders for compatible NTSC-U input.
- Missing runtime DLL repair integrated into both installation paths.
- Existing v0.1.0 installation update, without re-extracting the game.
- Launcher displays the installed release version.

## Downloads

- **Full setup:** For new users. Follow the included setup instructions
  and provide your own compatible game data.
- **Update:** For a working v0.1.0 installation. Keep your original verified
  v0.1.0 setup package; the updater uses its local build dependencies.

See the installation guide. Before upgrading, back up important save data.

## Known limitations

- Separate save directories for OpenGL and Vulkan; switch back to access
  the original backend's progress. No automatic save migration.
- Original 30 FPS game timing; no native 60 FPS patch yet.
- NTSC-U and Windows x64 tested. PAL, Linux/Proton/Steam Deck and DX12
  are future work.
- Some hardware/driver combinations may exhibit rendering problems or
  performance issues. Vulkan remains experimental.

Thanks to everyone who has reported bugs, supplied logs, and tested the
project. Your feedback helps guide the next update.

This unofficial project requires your own original compatible game data.
No game downloads or installed game data are included.
