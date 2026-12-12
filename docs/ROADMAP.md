# Development roadmap

## R2 baseline — achieved locally

- Preserve original OpenGL and add native Vulkan as an independent selectable API.
- Share graphics-state decoding, enhancement kernels and backend interfaces where appropriate.
- Preserve the original graphical corrections and THP guard; compile-check R2 and retain independent caches.
- Use one existing launcher and protect the user's main installation and saves.

## Before first public playable alpha

- Complete provenance and redistribution review; resolve retained source and generated shader/font data notices.
- Validate the current R2 clean-build pipeline from ISO, standalone and split WBFS, and extracted DATA folder supplied by the user and locally supplied dependencies; no automatic tool or driver installation.
- Fresh Windows test of the integrated R2 offline builder and both rendering paths; preserve OpenGL as default.
- Verify complete main-menu and gameplay parity, including bloom color, fog, DoF, SSAO, self-shadowing, THP, MSAA and texture filtering. Test at multiple scales and across AMD, NVIDIA and Intel where possible.
- Improve resource lifetime and EFB cache reclamation without discarding live GPU-only copies. Validate extended sessions and shader/pipeline cache persistence.
- Validate save compatibility and backups before unifying save storage. Test installer and rollback on a clean machine.
- Finalize launcher art permissions, shortcuts, documentation and diagnostics redaction.

## Frame-rate research

1. Keep original 30 FPS as a selectable, unchanged baseline.
2. Audit the guest timing, simulation tick, GPU/VI synchronization, camera, input, animation, physics, combat, scripts, audio and cutscenes. Investigate existing frame-rate patch limitations, not blindly port them.
3. Research true native 60 FPS or render/simulation decoupling if feasible. Validate throughout the game on both APIs. Do not make 60 FPS a default before parity.
4. If true 60 FPS is unreliable, research optional frame interpolation; distinguish generated frames from native FPS. Protect HUD, subtitles, THP video, camera cuts and temporal history. Measure input latency and artifacts at 30 FPS base rate.
5. Longer-term: optional higher refresh presentation and DirectX 12, subject to architecture and validation.

No target release date or guarantee of native 60 FPS is implied.
