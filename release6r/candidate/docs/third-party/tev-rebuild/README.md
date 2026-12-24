# TEV shader corresponding-source helper

The original v0.1.0 shipped header names a historical generation script that is absent from this source snapshot. This replacement helper derives the 88 canonical register keys from the checked-in TEV program database, invokes the existing GX GLSL generator and Vulkan interface translator, and exports both shader stages. No game image, extracted data, graphics hardware or internet is needed. The 88 reconstructed vertex sources are included; the 88 existing fragment sources are already in `shaders/`.

Run from any directory using an existing Python and C++17 compiler:

```
python rebuild.py --repository PATH_TO_REPOSITORY --cxx PATH_TO_CLANG_OR_GXX --output NEW_DIRECTORY_OUTSIDE_REPOSITORY
```

To additionally build the SPIR-V modules and a separate candidate header, append `--glslang PATH_TO_GLSLANGVALIDATOR --spirv-val PATH_TO_SPIRV_VAL`. Use the same SDK version 1.4.309.0 as the release. This mode validates each module and reports binary equality against the existing header. It never replaces the header automatically. No claim of byte-identical SPIR-V reconstruction until tested with the Windows SDK.

Verified locally with GCC 14: 88 register keys round-trip exactly; 176 GLSL sources exported; all 88 fragment texts match the shipped files after normalizing line endings. All 176 original SPIR-V modules pass the existing structural audit; Windows SDK compilation of the new helper output has not been performed. Preserve original upstream notices. This helper does not modify renderer, game, or builder files.
