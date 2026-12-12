# v0.1.0 extracted-folder-only builder

See [installation and release notes](../docs/EXTRACTED-FOLDER-RELEASE.md). Use the folder-only dependency kit included alongside Setup.exe; older kits are intentionally rejected. Run Setup.exe, select your already-extracted NTSC-U DATA folder (or its parent), and choose a fresh installation location. No additional developer tool installation is needed; Microsoft Visual C++ x64 and current GPU drivers are prerequisites.

Developer CLI: `python.exe -E -s -B builder/build_from_dump.py --kit PATH --vulkan-sdk PATH --dump PATH_TO_EXTRACTED_DATA --destination NEW_PATH --bundled` using the verified kit Python. No ISO or WBFS support. `--verify-only` checks the manifests without building. Keep the original game files private. The prior build and save data are untouched.

Run `python -E -s -B -m unittest discover -s builder -p 'test_*.py'` for offline fixture checks. These are not Windows compilation or gameplay tests.
