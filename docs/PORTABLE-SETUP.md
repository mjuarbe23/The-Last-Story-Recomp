# Portable setup — extracted-folder-only

See [current instructions](EXTRACTED-FOLDER-RELEASE.md). Extract the complete setup archive and keep Setup.exe, repository, kit and sdk together. Select an already-extracted NTSC-U DATA folder. The separate verified folder-only kit is required for developer reassembly. `builder/assemble_portable_setup.py` accepts that kit, an audited Vulkan SDK, and a new output folder; it does not copy any disc reader. Preserve the supplied license and source supplement alongside any assembled candidate. Windows and legal verification remain required.
