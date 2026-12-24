"""Audit actual shipped GX SPIR-V: indexed draw/triangle merging may not change ID-dependent shader inputs."""
from pathlib import Path
import re
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
s=(rt/'tls_vk_tev_spirv.hpp').read_text()
words=[int(x,16) for x in re.findall(r'0x([0-9a-fA-F]+)u',s)]
head=s[:s.index('0x07230203')];pairs=re.findall(r'\{(\d+),(\d+),(\d+),(\d+)\}',head)
ids={5,6,7,42,43,4426}
count=0
for a,b,c,d in pairs:
 for offset,size in [(int(a),int(b)),(int(c),int(d))]:
  w=words[offset:offset+size];assert w[0]==0x07230203;i=5
  while i<len(w):
   n=w[i]>>16;op=w[i]&65535;assert n and i+n<=len(w);args=w[i+1:i+n]
   assert not (op==71 and len(args)>=3 and args[1]==11 and args[2] in ids)
   assert not (op==72 and len(args)>=4 and args[2]==11 and args[3] in ids)
   i+=n
  count+=1
assert count==176
assert not re.search(r'gl_(VertexID|VertexIndex|InstanceID|InstanceIndex|PrimitiveID|DrawID)',(rt/'gxshader.cpp').read_text())
print('PASS: all 176 shipped GX shader modules and current GX source generator have no invocation-ID inputs affected by indexing or triangle coalescing')
