#!/usr/bin/env python3
"""Verify exact preservation of the original GL SMAA source and all generated shader ABIs."""
from pathlib import Path
import hashlib,re,sys
root=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(root))
import compile_spirv
r=root/'source/wiikit/runtime'
shared=(r/'tls_graphics_smaa.hpp').read_text()
block=shared[shared.index('// The exact reference SMAA algorithm'):shared.rindex('}')]
block=block.replace('inline std::string tls_smaa_source(', 'std::string tls_smaa_source(').replace('inline constexpr const char* TLS_SMAA_', 'const char* TLS_SMAA_')
assert hashlib.sha256(block.encode()).hexdigest()=='a743430666176bb8af6bc3f7ab217c05639ec9c1c707fd18e4490194496025d3', 'GL SMAA source/wrappers changed'
compile_spirv.verify_utility_sources()
print('PASS exact original OpenGL SMAA generation and wrapper source; Vulkan descriptor-only translations')
