#!/usr/bin/env python3
"""Offline EFB conversion shader compiler. No downloads or system changes.

Requires an existing glslangValidator binary in VULKAN_SDK/Bin or PATH.
Compiles GLSL into SPIR-V and writes a C++ header (written atomically).
"""
from pathlib import Path
import os, re, shutil, subprocess, struct, sys, tempfile

ROOT=Path(__file__).resolve().parent
SRC=ROOT/'shaders'
DEFAULT_OUT=ROOT/'tls_vk_efb_copy_spirv.hpp'

def compiler():
    exe = 'glslangValidator.exe' if os.name=='nt' else 'glslangValidator'
    candidates=[]
    sdk=os.environ.get('VULKAN_SDK','')
    if sdk: candidates.append(Path(sdk)/'Bin'/exe)
    # User's known Windows SDK (not added to system PATH):
    if os.name=='nt': candidates.append(Path('C:/VulkanSDK/1.4.309.0/Bin/glslangValidator.exe'))
    match=shutil.which(exe)
    if match:candidates.append(Path(match))
    return next((p for p in candidates if p.is_file()),None)

def words(data):
    if len(data)<20 or len(data)%4 or int.from_bytes(data[:4],'little')!=0x07230203:
        raise ValueError('Unexpected SPIR-V data')
    return struct.unpack('<'+'I'*(len(data)//4),data)

def verify_utility_sources():
    # Verify checked-in GLSL against the sole shared C++ kernel source before
    # shader compilation. Only the API interface is translated.
    header=(ROOT/'source/wiikit/runtime/tls_graphics_utility_shaders.hpp').read_text(encoding='utf-8')
    def kernel(name):
        m=re.search(r'\b'+name+r'\s*=\s*R"\((.*?)\)";',header,re.S)
        if not m: raise RuntimeError('Missing shared utility kernel: '+name)
        return m.group(1)
    def one(s,old,new):
        if s.count(old)!=1: raise RuntimeError('Unexpected utility shader interface: '+old)
        return s.replace(old,new)
    v=kernel('FULLSCREEN_VS')
    if v.count('gl_VertexID')!=2: raise RuntimeError('Unexpected utility vertex interface')
    expected={'utility.vert':v.replace('gl_VertexID','gl_VertexIndex')}
    for p in ('FXAA','CAS','EASU','RCAS'):
        s=kernel('TLS_'+('FSR_'+p if p in ('EASU','RCAS') else p)+'_FS')
        s=one(s,'layout(binding = 0)','layout(set = 0, binding = 0)') if p=='FXAA' else one(s,'layout(binding=0)','layout(set=0,binding=0)')
        if p=='CAS': s=one(s,'layout(location=0) uniform int u_strength;','layout(push_constant) uniform UtilityParams { int u_strength; };')
        elif p=='EASU': s=one(s,'layout(location=0) uniform ivec2 u_inputSize;\nlayout(location=1) uniform ivec2 u_outputSize;','layout(push_constant) uniform UtilityParams { ivec2 u_inputSize; ivec2 u_outputSize; };')
        elif p=='RCAS': s=one(s,'layout(location=0) uniform float u_sharp;','layout(push_constant) uniform UtilityParams { float u_sharp; };')
        expected['utility_'+p.lower()+'.frag']=s
    # SMAA is the exact original GL kernel + wrappers, only descriptor ABI changes.
    import ast
    base=ROOT/'source/wiikit/runtime'
    sh=(base/'tls_graphics_smaa.hpp').read_text(encoding='utf-8')
    vendor=(base/'tls_smaa_vendor.hpp').read_text(encoding='utf-8')
    vendor_body=re.search(r'R"TLS_SMAA_07\((.*?)\)TLS_SMAA_07"',vendor,re.S).group(1)
    prefix_block=sh.split('std::string text =',1)[1].split(';\n',1)[0]
    prefix=''.join(ast.literal_eval(x) for x in re.findall(r'"(?:[^"\\]|\\.)*"',prefix_block))
    for stage in ('EDGE','WEIGHT','BLEND'):
        wrap=re.search(r'TLS_SMAA_'+stage+r'_WRAP\s*=\s*R"TLSWRAP\((.*?)\)TLSWRAP";',sh,re.S).group(1)
        shader=prefix+vendor_body+wrap
        shader=one(shader,'layout(binding=0) uniform sampler2D u_tex0;','layout(set=0,binding=0) uniform sampler2D u_tex0;')
        if stage=='WEIGHT':
            shader=one(shader,'layout(binding=1) uniform sampler2D u_area;','layout(set=0,binding=1) uniform sampler2D u_area;')
            shader=one(shader,'layout(binding=2) uniform sampler2D u_search;','layout(set=0,binding=2) uniform sampler2D u_search;')
        if stage=='BLEND':
            shader=one(shader,'layout(binding=1) uniform sampler2D u_blend;','layout(set=0,binding=1) uniform sampler2D u_blend;')
        expected['utility_smaa_'+stage.lower()+'.frag']=shader
    for path,source in expected.items():
        if (SRC/path).read_text(encoding='utf-8')!=source:
            raise RuntimeError('Shared utility shader source mismatch: '+path)
    print('PASS: eight Vulkan utility sources match shared kernels and interfaces')

def verify_msaa_source():
    original=(ROOT/'source/wiikit/runtime/tls_msaa_v1.inl').read_text(encoding='utf-8')
    m=re.search(r'depth_fs = R"MSAA\((.*?)\)MSAA";',original,re.S)
    if not m: raise RuntimeError('Original GL depth resolve shader missing')
    expected=m.group(1).replace('#version 450 core\n','#version 450 core\n// Same sample-zero policy as tls_msaa_v1.inl in the preserved OpenGL master.\n').replace('layout(binding=0)','layout(set=0,binding=0)')
    if (SRC/'efb_msaa_depth.frag').read_text(encoding='utf-8')!=expected:
        raise RuntimeError('MSAA depth resolve no longer matches original sample-zero shader')
    print('PASS: MSAA depth resolve matches original GL shader (descriptor ABI only)')

def verify_bloom_source():
    shared=(ROOT/'source/wiikit/runtime/tls_graphics_bloom.hpp').read_text(encoding='utf-8')
    shader=re.search(r'TLS_BLOOM_BLUR_FS\s*=\s*R"\((.*?)\)";',shared,re.S).group(1)
    old='layout(location=0) uniform ivec2 u_direction;\nlayout(location=1) uniform int u_radius;\nlayout(location=2) uniform float u_gain;\nlayout(location=3) uniform ivec2 u_output_size;'
    new='layout(push_constant) uniform BloomParams { ivec2 u_direction; int u_radius; float u_gain; ivec2 u_output_size; };'
    if shader.count(old)!=1: raise RuntimeError('Bloom push ABI changed')
    expected=shader.replace('layout(binding=0)','layout(set=0,binding=0)').replace(old,new)
    if (SRC/'efb_bloom.frag').read_text(encoding='utf-8')!=expected: raise RuntimeError('Bloom source differs from original shared kernel')
    print('PASS original bloom kernel, descriptor/push ABI only')

def verify_dof_sources():
    original=(ROOT/'source/wiikit/runtime/tls_dof_high_v1.inl').read_text(encoding='utf-8')
    vertex,fragment=[re.search(r'const std::string '+name+r' = R"GLSL\((.*?)\)GLSL";',original,re.S).group(1) for name in ('vertex','fragment')]
    vertex=vertex.replace('out vec2 uv;','layout(location=0) out vec2 uv;').replace('gl_VertexID','gl_VertexIndex')
    fragment=fragment.replace('in vec2 uv;','layout(location=0) in vec2 uv;').replace('layout(binding=0)','layout(set=0,binding=0)').replace('layout(location=0) uniform ivec2 axis;\nlayout(location=1) uniform float step_px;','layout(push_constant) uniform DofParams { ivec2 axis; float step_px; };')
    if (SRC/'scene_dof.vert').read_text(encoding='utf-8')!=vertex or (SRC/'scene_dof.frag').read_text(encoding='utf-8')!=fragment: raise RuntimeError('DoF source differs from original kernel')
    print('PASS original DoF vertex/fragment kernels (Vulkan ABI only)')

def ssao_sources():
    original=(ROOT/'source/wiikit/runtime/tls_ssao_experiment_v0.inl').read_text(encoding='utf-8')
    declarations={
        'ao': ('layout(location=0) uniform vec4 cameraA;\nlayout(location=1) uniform vec4 cameraB;\nlayout(location=2) uniform vec2 signFlip;\nlayout(location=3) uniform vec2 invSize;', 'vec4 cameraA; vec4 cameraB; vec2 signFlip; vec2 invSize; vec4 cameraViewport;'),
        'filter': ('layout(location=0) uniform vec2 invSize;\nlayout(location=1) uniform vec4 cameraDepth;', 'layout(offset=0) vec2 invSize; layout(offset=16) vec4 cameraDepth; layout(offset=32) vec4 cameraViewport;'),
        'blend': ('layout(location=0) uniform vec2 invSize;\nlayout(location=1) uniform int renderMode;\nlayout(location=2) uniform vec4 cameraDepth;', 'layout(offset=0) vec2 invSize; layout(offset=8) int renderMode; layout(offset=16) vec4 cameraDepth; layout(offset=32) vec4 cameraViewport;'),
    }
    for name,(old,new) in declarations.items():
        source=re.search(r'\b'+name+r'_fs=R"SSAO\((.*?)\)SSAO";',original,re.S).group(1)
        if source.count(old)!=1: raise RuntimeError('SSAO interface changed: '+name)
        source=source.replace('layout(binding=','layout(set=0,binding=').replace(old,'layout(push_constant) uniform SsaoParams { '+new+' };')
        # Candidate Vulkan-only tuning; retain the GL v08 master unchanged.
        # All stages must agree on the minimum multiplier. Exact anchors catch drift.
        def change(old_text,new_text):
            nonlocal source
            if source.count(old_text)!=1: raise RuntimeError('SSAO contact tuning anchor changed: '+old_text)
            source=source.replace(old_text,new_text)
        if name=='ao':
            change('vec2 ndc=(uv*2.0-1.0)*signFlip;', 'vec2 ndc=(((uv-cameraViewport.xy)/cameraViewport.zw)*2.0-1.0)*signFlip;')
            change('vec3 fetchPos(vec2 uv){\n    float d=texture(depthImage,clamp(uv,vec2(0.000001),vec2(0.999999))).r;\n    return validDepth(d)?unproject(uv,d):vec3(0.0,0.0,-1e8);\n}', """bool inCamera(vec2 uv){return all(greaterThanEqual(uv,max(cameraViewport.xy,vec2(0.0))))&&all(lessThan(uv,min(cameraViewport.xy+cameraViewport.zw,vec2(1.0))));}
vec3 fetchPos(vec2 uv){
    if(!inCamera(uv))return vec3(0.0,0.0,-1e8);
    ivec2 size=textureSize(depthImage,0);
    ivec2 p=clamp(ivec2(floor(uv*vec2(size))),ivec2(0),size-1);
    vec2 center=(vec2(p)+0.5)/vec2(size);
    if(!inCamera(center))return vec3(0.0,0.0,-1e8);
    float d=texelFetch(depthImage,p,0).r;
    return validDepth(d)?unproject(center,d):vec3(0.0,0.0,-1e8);
}""")
            change('    float d=texture(depthImage,uv).r;\n    if(!validDepth(d)){color=vec4(1.0);return;}\n    vec3 P=unproject(uv,d);', '    vec3 P=fetchPos(uv);')
            change('    float occ=0.0;', """    // A reference 32-pixel footprint in camera space, not EFB space.
    // Preserve the near-field limit; grow the distance cutoff with projected
    // footprint so distant contacts are not automatically rejected.
    float radius=clamp(1.5*abs(P.z)*(64.0/1920.0)/abs(cameraA.x),0.9,6.0);
    float distanceScale=radius/0.9;
    float occ=0.0;""")
            change('mix(3.0,24.0,sqrt(t))*float(textureSize(depthImage,0).x)/1920.0','mix(3.0,32.0,t)*cameraViewport.z*float(textureSize(depthImage,0).x)/1920.0')
            change('if(dist<0.02||dist>0.9)continue;', 'if(dist<0.02*distanceScale||dist>radius)continue;')
            change('smoothstep(0.10,0.9,dist)', 'smoothstep(0.10*distanceScale,radius,dist)')
            change('dot(N,delta/dist)-0.16','dot(N,delta/dist)-0.10')
            change('(occ/32.0)*1.45,0.0,0.16','(occ/32.0)*2.5,0.0,0.30')
        elif name=='filter':
            change('clamp(a,0.84,1.0)','clamp(a,0.70,1.0)')
            change('void main(){', 'bool inCamera(vec2 uv){return all(greaterThanEqual(uv,max(cameraViewport.xy,vec2(0.0))))&&all(lessThan(uv,min(cameraViewport.xy+cameraViewport.zw,vec2(1.0))));}\nvoid main(){')
            change('if(!valid(centerD))','if(!inCamera(uv)||!valid(centerD))')
            change('if(!valid(d))continue;', 'if(!inCamera(qUV)||!valid(d))continue;')
        if name=='blend':
            change('outputColor=vec4(vec3(clamp(ao,0.84,1.0)),1.0);',
                   '''float factor=clamp(ao,0.70,1.0);
    // Filtered diagnostic displays the exact full-resolution multiplier used by On.
    if(renderMode==4){
        outputColor=vec4(vec3(clamp((factor-0.70)/0.30,0.0,1.0)),1.0);
        return;
    }
    outputColor=vec4(vec3(factor),1.0);''')
            change('void main(){', 'bool inCamera(vec2 uv){return all(greaterThanEqual(uv,max(cameraViewport.xy,vec2(0.0))))&&all(lessThan(uv,min(cameraViewport.xy+cameraViewport.zw,vec2(1.0))));}\nvoid main(){')
            change('if(covered){', 'if(covered&&inCamera(uv)){')
            change('if(!valid(tapD))continue;', 'if(!inCamera(tapUV)||!valid(tapD))continue;')
            anchor='    float ao=1.0;' 
            debug="""    // Raw diagnostic bypasses filtering; Filtered uses the exact On upsample below.
    if(renderMode==3){
        // Contrast-normalized AO: 1.0 = white, 0.70 = black. No game-color blend.
        float a=texture(filteredAO,uv).r;
        float gray=(covered&&inCamera(uv))?clamp((a-0.70)/0.30,0.0,1.0):1.0;
        outputColor=vec4(vec3(gray),1.0);
        return;
    }
    if(renderMode==5){
        // Blue = excluded depth, magenta = invalid reconstructed view Z.
        if(!covered){outputColor=vec4(0.0,0.0,0.5,1.0);return;}
        float z=eyeDepth(d);
        if(isnan(z)||isinf(z)||z>=-0.001||z<=-1e5){outputColor=vec4(1.0,0.0,1.0,1.0);return;}
        // Log depth across five decades; near is bright, far is dark.
        float gray=1.0-clamp((log2(-z)+3.321928)/16.60964,0.0,1.0);
        outputColor=vec4(vec3(gray),1.0);
        return;
    }
"""
            if source.count(anchor)!=1: raise RuntimeError('SSAO debug injection anchor changed')
            source=source.replace(anchor,debug+anchor)
        yield 'scene_ssao_'+name+'.frag', source

def verify_ssao_sources():
    for path,expected in ssao_sources():
        if (SRC/path).read_text(encoding='utf-8')!=expected: raise RuntimeError('SSAO Vulkan contact candidate source mismatch: '+path)
    print('PASS Vulkan SSAO viewport-aware contact candidate and exact filtered factor view; GL master preserved')

def verify_selfshadow_sources():
    header=(ROOT/'source/wiikit/runtime/tls_graphics_selfshadow_shaders.hpp').read_text(encoding='utf-8')
    for path,symbol in [('shadow_light.vert', 'LIGHT_VS'), ('shadow_depth.frag', 'DEPTH_FS'), ('shadow_receiver.vert', 'RECEIVER_VS'), ('shadow_overlay.frag', 'RECEIVER_FS')]:
        expected=re.search(r'\b'+symbol+r'=R"SS\((.*?)\)SS";',header,re.S).group(1)
        if (SRC/path).read_text(encoding='utf-8')!=expected: raise RuntimeError('Self-shadow v3 source mismatch: '+path)
    print('PASS self-shadow v3 four source/ABI matches')

def main():
    verify_utility_sources()
    verify_msaa_source()
    verify_bloom_source()
    verify_dof_sources()
    verify_ssao_sources()
    verify_selfshadow_sources()
    glslang=compiler()
    if not glslang:
        raise SystemExit('Existing Vulkan SDK glslangValidator not found; no installation attempted')
    validator=Path(glslang).with_name('spirv-val.exe' if os.name=='nt' else 'spirv-val')
    if not validator.is_file(): raise SystemExit('Existing SDK SPIR-V validator required; no installation attempted')
    with tempfile.TemporaryDirectory() as temp:
        results={}
        shader_specs=(('vert','vert','efb_copy.vert'),
                      ('frag','frag','efb_copy.frag'),
                      ('mask_frag','frag','efb_mask_clear.frag'),
                      ('msaa_depth','frag','efb_msaa_depth.frag'),
                      ('bloom_frag','frag','efb_bloom.frag'),
                      ('dof_vert','vert','scene_dof.vert'),
                      ('dof_frag','frag','scene_dof.frag'),
                      ('ssao_ao','frag','scene_ssao_ao.frag'),
                      ('ssao_filter','frag','scene_ssao_filter.frag'),
                      ('ssao_blend','frag','scene_ssao_blend.frag'),
                      ('shadow_light','vert','shadow_light.vert'),
                      ('shadow_depth','frag','shadow_depth.frag'),
                      ('shadow_receiver','vert','shadow_receiver.vert'),
                      ('shadow_overlay','frag','shadow_overlay.frag'),
                      ('gx_line','geom','gx_line.geom'),
                      ('gx_point','geom','gx_point.geom'),
                      ('utility_vert','vert','utility.vert'),
                      ('utility_fxaa','frag','utility_fxaa.frag'),
                      ('utility_cas','frag','utility_cas.frag'),
                      ('utility_easu','frag','utility_easu.frag'),
                      ('utility_rcas','frag','utility_rcas.frag'),
                      ('utility_smaa_edge','frag','utility_smaa_edge.frag'),
                      ('utility_smaa_weight','frag','utility_smaa_weight.frag'),
                      ('utility_smaa_blend','frag','utility_smaa_blend.frag'),
                      ('uber_vert','vert','uber_gx.vert'),
                      ('uber_frag','frag','uber_gx.frag'),
                      ('uber_dual_frag','frag','uber_gx_dual.frag'))
        for key,kind,source in shader_specs:
            target=Path(temp)/(f'{key}.spv')
            cmd=[str(glslang), '-V','--target-env','vulkan1.0', '-S',kind,
                 '-o',str(target),str(SRC/source)]
            p=subprocess.run(cmd,capture_output=True,text=True,timeout=35)
            if p.returncode:
                raise RuntimeError(f'{kind} compile failed:\n{p.stdout}\n{p.stderr}')
            binary=target.read_bytes()
            results[key]=words(binary)
            # A missing or rejected validator is a hard build gate.
            check=subprocess.run([str(validator),'--target-env','vulkan1.0',str(target)],capture_output=True,text=True,timeout=30)
            if check.returncode:
                raise RuntimeError(f'SPIR-V validation failed for {key}:\n{check.stdout}\n{check.stderr}')
        lines=['#pragma once', '#include <array>', '#include <cstdint>',
               '// Generated from the working OpenGL EFB-copy shader semantics.',
               'namespace tls_vk_efb_copy_spirv {']
        for key,arr in results.items():
            lines.append(f'inline constexpr std::array<uint32_t,{len(arr)}> {key} = {{')
            for i in range(0,len(arr),8):
                lines.append('  '+','.join(f'0x{word:08X}u' for word in arr[i:i+8])+',')
            lines.append('};')
        lines.append('}\n')
        out=Path(sys.argv[1]) if len(sys.argv)>1 else DEFAULT_OUT
        out.parent.mkdir(parents=True,exist_ok=True)
        t=out.with_name(out.name+'.staging')
        t.write_text('\n'.join(lines),encoding='ascii')
        os.replace(t,out)
        print('Compiled',len(results),'EFB, GX primitive and shared utility shaders offline:',out)
        print('SPIR-V words: vertex',len(results['vert']),'EFB conversion',len(results['frag']),'masked clear',len(results['mask_frag']))

if __name__=='__main__':main()
