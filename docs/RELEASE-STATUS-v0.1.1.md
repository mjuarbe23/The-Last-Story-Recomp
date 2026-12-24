# v0.1.1 source release status

The full local multi-format build passed the owner's real split-WBFS
precheck (12,913 files, 5.03 GB, original DOL verified). The owner tested
fresh installation in a separate directory, local compilation, launcher
label and initial gameplay with both OpenGL and Vulkan.

The owner also reported a separate upgrade over a working v0.1.0 install:
the v0.1.1 launcher label displayed, both backends entered gameplay, and
the existing Chapter 01 OpenGL save loaded and remained available when
switching back from Vulkan. Separate backend NAND directories are a known
limitation, not an observed save loss. This is not a full-game or all-GPU
certification; cross-renderer save unification is deferred.

The exact 507 frozen 6R files are retained. Host fixtures passed the
unmocked default/pure AES helper and ISO, whole/split WBFS and extracted
folder staging, 49 builder unit tests, update promotion, label and
rollback tests. No renderer changes were introduced during packaging.
The public source snapshot contains neither the local reader's embedded
decryption material nor its toolchain kit. License/provenance records
are retained as evidence, not a blanket redistribution clearance.

Note: earlier v0.1.0 and private development documents and the frozen
candidate's historical docs are preserved as archival records. Current
installation and upgrade instructions are in the root INSTALLATION.md.
