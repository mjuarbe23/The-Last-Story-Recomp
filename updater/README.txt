THE LAST STORY: RECOMPILED v0.1.1 — EXISTING INSTALLATION UPDATE

For a working v0.1.0 Windows x64 installation. No game disc or
re-extraction required. No bundled game executable or console keys.
Requires the original verified v0.1.0 setup ZIP/folder and at least
8 GiB free for local compilation. Do not delete that setup package.

1. Back up important saves separately. Close game and launcher.
2. Extract this ZIP to its own folder; run UPDATE-v0.1.1.cmd.
3. Enter the installed game folder containing pc-thelaststory and
   runtime (not the original setup folder).
4. Select the exact original v0.1.0 setup ZIP/folder when requested.
5. Wait for the candidate build and verification; approve promotion.
6. Reopen launcher; the version should be v0.1.1. Check both graphics
   backends, existing saves and settings. Only the Vulkan executable
   and its receipt, matching missing runtime DLLs, and launcher label
   are promoted. OpenGL executable, NAND, caches and settings retained.

Already applied the previous RC updater? Run FIX-LAUNCHER-LABEL.cmd
instead of repeating the build, if the launcher still says v0.1.0.

Rollback: close game/launcher and run ROLLBACK-v0.1.1.cmd using the same
installed folder. It restores the previous Vulkan binary and receipt;
matching DLL repairs stay. The release-aware label shows v0.1.0.

The frozen candidate directory contains historical provenance and
license records. Do not change its files; hash validation requires the
complete candidate. See RELEASE-NOTES.md and DISTRIBUTION-STATUS.md.
No claim of full-game stability or universal GPU compatibility.
