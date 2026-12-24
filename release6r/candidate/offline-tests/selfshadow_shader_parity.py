"""Check that the Vulkan source is an interface adaptation of the golden shader, not a new algorithm."""
from pathlib import Path
import re
rt=Path(__file__).resolve().parents[1]/'source/wiikit/runtime'
ref=(rt/'tls_selfshadow_v1.inl').read_text(); vk=(rt/'tls_graphics_selfshadow_shaders.hpp').read_text()
fields={int(n):name for n,name in re.findall(r'layout\(location=(\d+)\) uniform float (\w+);',ref)}
for name in ('LIGHT_VS','DEPTH_FS','RECEIVER_VS','RECEIVER_FS'):
    a=re.search(r'\b'+name+r'=R"SS\((.*?)\)SS";',ref,re.S)[1]
    b=re.search(r'\b'+name+r'=R"SS\((.*?)\)SS";',vk,re.S)[1]
    if name!='DEPTH_FS':
        push=re.search(r'layout\(push_constant\) uniform ShadowParams \{(.*?)\} shadow;\n',b,re.S)
        assert push
        assert [(int(i),n) for i,n in re.findall(r'layout\(offset=(\d+)\) float (\w+);',push[1])]==[(i*4,fields[i]) for i in range(17)]
        b=b.replace(push[0],'').replace('shadow.','')
    a=re.sub(r'layout\(location=\d+\) uniform float \w+;\n','',a).replace('#version 450 core','#version 450')
    b=b.replace('layout(set=0,binding=','layout(binding=').replace('layout(location=0) out vec3 eyeFrag;','out vec3 eyeFrag;').replace('layout(location=0) in vec3 eyeFrag;','in vec3 eyeFrag;')
    assert a==b,name
print('PASS: all four original self-shadow shaders preserved exactly after reversing Vulkan ABI adaptation; 68-byte push constants')
