# The Last Story: Recompiled v0.1.1

Release-preparation snapshot, December 24, 2026.

An unofficial Windows PC native recompilation project based on Samuele
Voltan's pc-thelaststory and WiiKit. Uses the owner's compatible NTSC-U
(SLSEXJ) input; the original game is not included.

## What's new since v0.1.0

- Integrated the frozen, previously hardware-tested 6R Vulkan optimization
  source. OpenGL remains an independent baseline.
- Preserved existing graphics features, original 30 FPS timing, launcher
  settings, controller support, saves and shader-cache policy.
- Integrated the runtime dependency repair (libc++, libunwind and
  libwinpthread-1 beside both executable slots).
- Launcher version is derived from the installed release receipt, not a
  hardcoded version; a normal updater rollback displays v0.1.0.
- Local, manifest-verified compilation; no game download or generated game
  executable distributed.

## Known limitations

- Vulkan remains experimental. Neither sustained 30 FPS on all hardware
  nor full enhancement parity across the entire game is guaranteed.
- Windows x64 is the tested platform. Linux/Proton/Steam Deck, PAL and
  native 60 FPS are roadmap work, not advertised as supported.
- OpenGL white/black-screen reports on some Intel/Proton systems are
  unresolved. Use Vulkan where it works.
- Visual C++ x64 runtime may be required. No silent system installation.
- Public redistribution review is limited; see the distribution status.

See README.txt for upgrade, prerequisites and rollback instructions. No ISO/WBFS input is necessary for this update.
