# Build status — R2 source and builder candidate

The R2 renderer and shader inputs are unchanged from the archived, locally compiled R2 build. The outdated OpenGL-only builder has been replaced by a single current offline source builder (`builder/build_from_dump.py`). It uses explicit local dependencies, the verified original game fingerprint and generated-code parity, shader SDK validation, the original enhancement gate and compiled THP hook check, and stages both APIs in one launcher with a fresh, hash-bound early-integration receipt. No release approval is generated. The separate Vulkan NAND/cache policy remains in place. The fresh OpenGL executable uses the R2 unified runtime rather than the older installed known-good executable; hardware regression testing is required.

See [builder instructions](../builder/README.md) for the current dependency prerequisites. The repository excludes the locally supplied disc reader containing console keys, game assets, fonts/DSP resources, tool binaries and artwork. The historical private dependency kit is not redistributed and no old installer is executed. The runtime shader preflight's captured New Game shader pair is omitted from this source candidate pending review; it is not run by the builder. This repository remains private pending rights and provenance review.

## Release gates still pending

- Fresh ISO, WBFS and extracted-folder Windows builds were reported complete. Both APIs reached Chapter 1 following the first-launch save guard correction; one matching scene was visually compared. Real split-WBFS, save/reload, enhancement, controller/audio and shortcut validation remain.
- Validate sustained Vulkan cache behavior, stability and performance, including non-AMD hardware. Do not treat the R2 14m38s normal exit as full-game certification.
- Pin exact upstream revisions and complete licensing/provenance review for all modified source, resources and shader material. Design a redistributable dependency provisioning workflow before a public installer.

No original game files, logs, private configuration or compiled game binaries are distributed here. The source manifest identifies exact inputs but does not certify safety of dependencies or GPU correctness.

Private portable setup assembly scripts are included. The actual SDK inputs are supplied by the owner locally; no compiled Setup.exe or redistributable tool bundle is included. Windows assembly and clean-machine verification are pending.

The owner reported a successful Windows installation from the timestamp-corrected lean package. This successor incorporates launcher text and SSAO label changes only (plus regression tests and documentation); retest the new package on Windows. Clean-PC and redistribution checks remain pending.
