# v0.1.0 compliance addendum — 2026-12-12

This addendum records new completed work and the remaining owner decisions. It supersedes stale statements that the upstream license downloads are missing; it does not assert legal clearance.

## Completed

- All 18 entries in the downloaded license/source manifest match the actual files by SHA-256, including four source archives (Dolphin, MinGW-w64, llvm-mingw build scripts, PyCryptodome).
- The 88 shader register rows consist solely of 3,590 register/value tokens. Upstream's source README documents these as observed GX register state rather than disc assets. The included TEV source helper reconstructs 88 keys and 176 GLSL programs, with all 88 shipped fragment sources matching. See `third-party/tev-rebuild/README.md`. No actual game files were used.
- Dolphin's supplied source archive contains the matching 10,549-record symbol database and the source for the checksum adaptation. Retain the original copyright and license notices. Dolphin's root COPYING states most original code is GPL-2.0-or-later and the aggregate repository is GPLv3-compatible; the database has no verified separate per-file license in the supplied evidence.
- Microsoft Visual C++ x64 is already a documented prerequisite. No change.

## Decisions and remaining limitations

1. GPL-3.0-or-later is proposed for contributions whose copyright the project owner controls, preserving MIT and other upstream grants and respecting separately licensed files. Explicit owner authorization is necessary before making that license grant. A copy of the GPL-3 license is already included in the downloaded license supplement. The Python signature-checksum adaptation and corresponding-source scope still require appropriate treatment; the exact source archives and build scripts should accompany relevant binaries.
2. The current private installer contains literal Wii key material in its disc reader; the full Dolphin source archive also includes console key-related source. Removing only the reader is not a complete key-exclusion strategy. Dolphin's July 20, 2023 statement describes Nintendo's anti-circumvention objection that prevented its Steam release, not a court judgment against Dolphin. Its continued availability is not a legal safe harbor. See https://dolphin-emu.org/blog/2023/07/20/what-happened-to-dolphin-on-steam/ and https://www.law.cornell.edu/uscode/text/17/1201 . A key-free distribution using already-extracted game data would reduce this particular risk; a separate locally supplied reader could preserve direct ISO/WBFS functionality but adds a prerequisite and does not automatically establish legality. No input format has been changed here.
3. Embedded reusable precache glyphs were previously identified as Inter; the exact font revision and generation recipe remain unverified. The Inter OFL notice is collected, but it does not independently prove provenance. The remaining dependency-source scope and game-derived metadata (including manually identified function addresses/names) have not been conclusively cleared. No claim of legal advice or certification.

The tested installer and repository are untouched by this addendum. Preserve them as the private baseline. Do not distribute installed game data. The provided helper and vertex sources are a source supplement, not a new game installer.
