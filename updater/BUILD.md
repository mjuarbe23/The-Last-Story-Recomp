# Reconstruct the source-only update package

The current release updater's top-level scripts are included byte-for-byte.
The frozen Vulkan candidate is shared at ../release6r/candidate; its two
manifests are in ../release6r. To assemble the same file inventory locally
without copying any installed game or toolchain:

```shell
python -B updater/package_update.py /path/to/new-output-folder
```

Run from the repository or use the script's absolute path. The output
directory must not exist or overlap this repository or its contents.
The helper verifies each candidate hash, then copies the existing scripts,
candidate and two manifests. The output has the same file bytes as the
tested RC3 update; ZIP compression/timestamps may differ. It does not build
the game, fetch dependencies, include console keys, or run the updater.
Users of the release ZIP should follow its README.txt, not this developer
packaging instruction.
