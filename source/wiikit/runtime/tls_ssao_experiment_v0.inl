// TLS_SSAO_STABLE_V08 -- unbiased AO normalization and nonperiodic taps. OFF by default.
// The old post-XFB colour-equality mask is intentionally REMOVED. In SSAO mode,
// a private scene depth snapshot is taken at the 3D -> orthographic boundary;
// AO is DEFERRED until the observed final scene-composite -> HUD transition.
// If this exact safe boundary is not observed, SSAO is skipped.
// The GL blend preserves every existing MSAA colour sample and the EFB alpha/depth.
// Off mode skips all of this. Do not enable SSAO on unknown scenes without tests.
namespace tls_ssao_experiment_v0 {
static int mode() {
    static const int v = [] {
        const char *p = std::getenv("TLS_SSAO_MODE");
        return p && std::strcmp(p, "mask") == 0 ? 1 :
               p && std::strcmp(p, "preview") == 0 ? 2 : 0;
    }();
    return v;
}
static GLuint scene_fbo=0, scene_col=0, scene_dep=0;
static GLuint ao_fbo=0, ao_col=0, filter_fbo=0, filter_col=0;
static GLuint prog_ao=0, prog_filter=0, prog_blend=0;
static int efb_w=0, efb_h=0, ao_w=0, ao_h=0;
static bool failed=false, snapped=false, have_cam=false, dirty_after_snapshot=false;
static bool applied=false, unsafe_camera=false, suspicious_frame=false;
static unsigned clear_hits=0, redraw_hits=0, eligible=0, thp_copies=0;
static unsigned successful_frames=0, skipped_frames=0, late_redraw_frames=0;
static uint64_t frame=~uint64_t(0);
static float cam[10]={};

// Existing runtime GL loader exposes only the integer program-uniform family.
// Only the float program-uniform entry points are loaded locally in SSAO mode.
using Uniform2fFn=void (*)(GLuint,GLint,GLfloat,GLfloat);
using Uniform4fFn=void (*)(GLuint,GLint,GLfloat,GLfloat,GLfloat,GLfloat);
static Uniform2fFn u2f=nullptr;
static Uniform4fFn u4f=nullptr;
static bool load_uniforms() {
    if(!u2f)u2f=reinterpret_cast<Uniform2fFn>(SDL_GL_GetProcAddress("glProgramUniform2f"));
    if(!u4f)u4f=reinterpret_cast<Uniform4fFn>(SDL_GL_GetProcAddress("glProgramUniform4f"));
    if(u2f&&u4f)return true;
    failed=true;rt_log("TLS_SSAO_V08 DISABLED: missing OpenGL float program-uniform functions");
    return false;
}

// AO is evaluated at half EFB resolution with central/one-sided depth derivative
// selection. A separate bilateral filter denoises it in AO space; a depth-matched
// 2x2 upsample then reconstructs at full EFB resolution. The late composite hook
// and HUD/THP safety controls below are UNCHANGED.
static constexpr const char *ao_fs=R"SSAO(#version 450 core
layout(binding=0) uniform sampler2D depthImage;
layout(location=0) uniform vec4 cameraA;
layout(location=1) uniform vec4 cameraB;
layout(location=2) uniform vec2 signFlip;
layout(location=3) uniform vec2 invSize;
layout(location=0) out vec4 color;
vec3 unproject(vec2 uv,float d){
    float den=d-cameraB.w+cameraB.z*cameraB.x;
    if(abs(den)<1e-8)return vec3(0.0,0.0,-1e8);
    float z=-cameraB.z*cameraB.y/den;
    vec2 ndc=(uv*2.0-1.0)*signFlip;
    return vec3(-z*(ndc.x+cameraA.y)/cameraA.x,
                -z*(ndc.y+cameraA.w)/cameraA.z,z);
}
bool validDepth(float d){return d>0.00001&&d<0.99999;}
vec3 fetchPos(vec2 uv){
    float d=texture(depthImage,clamp(uv,vec2(0.000001),vec2(0.999999))).r;
    return validDepth(d)?unproject(uv,d):vec3(0.0,0.0,-1e8);
}
bool validPos(vec3 p){return all(lessThan(abs(p),vec3(1e5)))&&p.z < -0.001;}
// Stable per-pixel hash avoids repeating Bayer-row/column patterns. Not animated:
// camera motion never changes the seed for a given screen pixel.
float randomRotation(ivec2 pixel){
    uint h=uint(pixel.x)*0x9E3779B9u ^ uint(pixel.y)*0x85EBCA77u;
    h^=h>>16; h*=0x7FEB352Du; h^=h>>15; h*=0x846CA68Bu; h^=h>>16;
    return (float(h & 0x00FFFFFFu)+0.5)*(6.28318530718/16777216.0);
}
void main(){
    vec2 uv=gl_FragCoord.xy*invSize;
    float d=texture(depthImage,uv).r;
    if(!validDepth(d)){color=vec4(1.0);return;}
    vec3 P=unproject(uv,d);
    if(!validPos(P)){color=vec4(1.0);return;}

    // Sample one AO texel (two full-resolution depth texels) on either side.
    // Choose the neighbor on the same surface, not one across a silhouette.
    vec2 aoStep=invSize;
    vec3 R=fetchPos(uv+vec2(aoStep.x,0.0));
    vec3 L=fetchPos(uv-vec2(aoStep.x,0.0));
    vec3 U=fetchPos(uv+vec2(0.0,aoStep.y));
    vec3 D=fetchPos(uv-vec2(0.0,aoStep.y));
    float r=validPos(R)?abs(R.z-P.z):1e12;
    float l=validPos(L)?abs(L.z-P.z):1e12;
    float u=validPos(U)?abs(U.z-P.z):1e12;
    float b=validPos(D)?abs(D.z-P.z):1e12;
    float threshold=max(0.08,abs(P.z)*0.025);
    if(min(r,l)>threshold||min(u,b)>threshold){color=vec4(1.0);return;}
    vec3 dx=(r<=l)?(R-P):(P-L);
    vec3 dy=(u<=b)?(U-P):(P-D);
    if(length(dx)<1e-6||length(dy)<1e-6){color=vec4(1.0);return;}
    vec3 N=normalize(cross(dx,dy));
    if(dot(N,P)>0.0)N=-N;

    // Stable, nonperiodic per-pixel direction offsets eliminate the exact
    // repeated 4x4 screen-space pattern from v0.7. The bilateral pass below
    // reduces any remaining random sample variance.
    float rotation=randomRotation(ivec2(gl_FragCoord.xy));
    vec2 px=1.0/vec2(textureSize(depthImage,0));
    float occ=0.0;
    for(int k=0;k<32;++k){
        float t=(float(k)+0.5)/32.0;
        float angle=float(k)*2.39996323+rotation;
        float rad=mix(3.0,24.0,sqrt(t))*float(textureSize(depthImage,0).x)/1920.0;
        vec2 suv=clamp(uv+vec2(cos(angle),sin(angle))*rad*px,
                       vec2(0.000001),vec2(0.999999));
        vec3 Q=fetchPos(suv);
        if(!validPos(Q))continue;
        vec3 delta=Q-P;
        float dist=length(delta);
        // Contact-oriented sampling, not broad full-scene dimming.
        if(dist<0.02||dist>0.9)continue;
        float hemi=max(dot(N,delta/dist)-0.16,0.0);
        occ+=hemi*(1.0-smoothstep(0.10,0.9,dist));
    }
    // Missing/invalid taps are unoccluded, NOT removed from the denominator.
    // v0.7 divided by only valid taps, exaggerating AO at depth silhouettes.
    // Normalizing by the full fixed kernel prevents those false dark fringes.
    float darkness=clamp((occ/32.0)*1.45,0.0,0.16);
    color=vec4(vec3(1.0-darkness),1.0);
}
)SSAO";

static constexpr const char *filter_fs=R"SSAO(#version 450 core
layout(binding=0) uniform sampler2D sceneDepth;
layout(binding=1) uniform sampler2D rawAO;
layout(location=0) uniform vec2 invSize;
layout(location=1) uniform vec4 cameraDepth;
layout(location=0) out vec4 outputColor;
float eyeDepth(float d){
    float den=d-cameraDepth.w+cameraDepth.z*cameraDepth.x;
    return abs(den)>1e-8?-cameraDepth.z*cameraDepth.y/den:-1e8;
}
bool valid(float d){return d>0.00001&&d<0.99999;}
void main(){
    ivec2 center=ivec2(gl_FragCoord.xy);
    ivec2 dimensions=textureSize(rawAO,0);
    vec2 uv=(vec2(center)+0.5)*invSize;
    float centerD=texture(sceneDepth,uv).r;
    if(!valid(centerD)){outputColor=vec4(1.0);return;}
    float z0=eyeDepth(centerD);
    float sigmaZ=max(0.04,abs(z0)*0.014);
    float total=0.0,weight=0.0;
    for(int j=-2;j<=2;++j){
        for(int i=-2;i<=2;++i){
            ivec2 q=clamp(center+ivec2(i,j),ivec2(0),dimensions-ivec2(1));
            vec2 qUV=(vec2(q)+0.5)*invSize;
            float d=texture(sceneDepth,qUV).r;
            if(!valid(d))continue;
            float dz=abs(eyeDepth(d)-z0);
            float spatial=exp(-0.30*float(i*i+j*j));
            float edge=exp(-dz/sigmaZ);
            float w=spatial*edge;
            total+=texelFetch(rawAO,q,0).r*w;
            weight+=w;
        }
    }
    float a=weight>1e-5?total/weight:texelFetch(rawAO,center,0).r;
    outputColor=vec4(vec3(clamp(a,0.84,1.0)),1.0);
}
)SSAO";

static constexpr const char *blend_fs=R"SSAO(#version 450 core
layout(binding=0) uniform sampler2D sceneDepth;
layout(binding=1) uniform sampler2D filteredAO;
layout(location=0) uniform vec2 invSize;
layout(location=1) uniform int renderMode;
layout(location=2) uniform vec4 cameraDepth;
layout(location=0) out vec4 outputColor;
float eyeDepth(float d){
    float den=d-cameraDepth.w+cameraDepth.z*cameraDepth.x;
    return abs(den)>1e-8?-cameraDepth.z*cameraDepth.y/den:-1e8;
}
bool valid(float d){return d>0.00001&&d<0.99999;}
void main(){
    vec2 uv=gl_FragCoord.xy*invSize;
    float d=texture(sceneDepth,uv).r;
    bool covered=valid(d);
    if(renderMode==1){
        // Unchanged late-composite scene mask, before the game's HUD draws.
        outputColor=covered?vec4(0.04,0.86,0.20,0.63):vec4(0.0);
        return;
    }
    float ao=1.0;
    if(covered){
        // Explicit 2x2 depth-guided half-res upsampling. Avoid interpolating
        // foreground and background AO together at object silhouettes.
        ivec2 dims=textureSize(filteredAO,0);
        vec2 pos=uv*vec2(dims)-vec2(0.5);
        ivec2 base=ivec2(floor(pos));
        vec2 f=fract(pos);
        float z0=eyeDepth(d);
        float sigmaZ=max(0.04,abs(z0)*0.014);
        float total=0.0, weight=0.0;
        for(int y=0;y<2;++y){
            for(int x=0;x<2;++x){
                ivec2 p=clamp(base+ivec2(x,y),ivec2(0),dims-ivec2(1));
                vec2 tapUV=(vec2(p)+0.5)/vec2(dims);
                float tapD=texture(sceneDepth,tapUV).r;
                if(!valid(tapD))continue;
                float bilinear=(x==0?1.0-f.x:f.x)*(y==0?1.0-f.y:f.y);
                float dz=abs(eyeDepth(tapD)-z0);
                float w=bilinear*exp(-dz/sigmaZ);
                total+=texelFetch(filteredAO,p,0).r*w;
                weight+=w;
            }
        }
        ao=weight>1e-5?total/weight:1.0;
    }
    outputColor=vec4(vec3(clamp(ao,0.84,1.0)),1.0);
}
)SSAO";

static void make_tex(GLuint &tex,GLenum fmt,int w,int h,bool linear){
    glCreateTextures(GL_TEXTURE_2D,1,&tex);
    if(!tex)return;
    glTextureStorage2D(tex,1,fmt,w,h);
    glTextureParameteri(tex,GL_TEXTURE_MIN_FILTER,linear?GL_LINEAR:GL_NEAREST);
    glTextureParameteri(tex,GL_TEXTURE_MAG_FILTER,linear?GL_LINEAR:GL_NEAREST);
    glTextureParameteri(tex,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTextureParameteri(tex,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
}
static bool init_scene(){
    if(failed)return false;
    if(scene_fbo)return true;
    efb_w=EFB_W*S;efb_h=EFB_H*S;
    make_tex(scene_col,GL_RGBA8,efb_w,efb_h,false);
    make_tex(scene_dep,GL_DEPTH_COMPONENT32F,efb_w,efb_h,false);
    glCreateFramebuffers(1,&scene_fbo);
    if(scene_fbo){
        glNamedFramebufferTexture(scene_fbo,GL_COLOR_ATTACHMENT0,scene_col,0);
        glNamedFramebufferTexture(scene_fbo,GL_DEPTH_ATTACHMENT,scene_dep,0);
    }
    if(!scene_fbo||!scene_col||!scene_dep||
       glCheckNamedFramebufferStatus(scene_fbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE||
       glGetError()!=GL_NO_ERROR){
        failed=true;rt_log("TLS_SSAO_V08 DISABLED: scene snapshot FBO incomplete");return false;
    }
    return true;
}
static bool init_effect(){
    if(failed||!load_uniforms())return false;
    if(!prog_blend)prog_blend=link(FULLSCREEN_VS,blend_fs);
    if(mode()==2&&!prog_ao)prog_ao=link(FULLSCREEN_VS,ao_fs);
    if(mode()==2&&!prog_filter)prog_filter=link(FULLSCREEN_VS,filter_fs);
    if(!prog_blend||(mode()==2&&(!prog_ao||!prog_filter))){
        failed=true;rt_log("TLS_SSAO_V08 DISABLED: shader compile/link failed");return false;
    }
    if(mode()!=2||ao_fbo)return true;
    ao_w=(efb_w+1)/2;ao_h=(efb_h+1)/2;
    make_tex(ao_col,GL_R16F,ao_w,ao_h,false);
    make_tex(filter_col,GL_R16F,ao_w,ao_h,false);
    glCreateFramebuffers(1,&ao_fbo);
    glCreateFramebuffers(1,&filter_fbo);
    if(ao_fbo)glNamedFramebufferTexture(ao_fbo,GL_COLOR_ATTACHMENT0,ao_col,0);
    if(filter_fbo)glNamedFramebufferTexture(filter_fbo,GL_COLOR_ATTACHMENT0,filter_col,0);
    if(!ao_fbo||!ao_col||!filter_fbo||!filter_col||
       glCheckNamedFramebufferStatus(filter_fbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE||
       glCheckNamedFramebufferStatus(ao_fbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE||
       glGetError()!=GL_NO_ERROR){
        failed=true;rt_log("TLS_SSAO_V08 DISABLED: AO framebuffer incomplete");return false;
    }
    return true;
}

static bool apply_at_scene_boundary(){
    if(!snapped||thp_copies||failed||unsafe_camera||suspicious_frame)return false;
    if(!init_effect())return false;
    // All writes target the final composite EFB immediately BEFORE UI overlay draws.
    // No game shader, depth texture, XFB or guest EFB-copy texture is edited here.
    // The sole colour change (when enabled) is an SSAO enhancement on EFB RGB.
    if(mode()==2){
        glBindFramebuffer(GL_FRAMEBUFFER,ao_fbo);
        glViewport(0,0,ao_w,ao_h);
        glDisable(GL_SCISSOR_TEST);glDisable(GL_DEPTH_TEST);glDisable(GL_STENCIL_TEST);
        glDisable(GL_BLEND);glDisable(GL_COLOR_LOGIC_OP);glDisable(GL_CULL_FACE);
        glDepthMask(GL_FALSE);glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
        glUseProgram(prog_ao);
        u4f(prog_ao,0,cam[0],cam[1],cam[2],cam[3]);
        u4f(prog_ao,1,cam[4],cam[5],cam[6],cam[7]);
        u2f(prog_ao,2,cam[8],cam[9]);
        u2f(prog_ao,3,1.f/ao_w,1.f/ao_h);
        glBindTextureUnit(0,scene_dep);glBindSampler(0,0);
        glBindVertexArray(empty_vao);glDrawArrays(GL_TRIANGLES,0,3);
        if(GLenum err=glGetError();err!=GL_NO_ERROR){
            failed=true;rt_log("TLS_SSAO_V08 DISABLED: AO pass GL error=0x%X",(unsigned)err);
            glBindVertexArray(vao);return false;
        }
        // True AO-space bilateral denoise before final EFB composite.
        glBindFramebuffer(GL_FRAMEBUFFER,filter_fbo);
        glViewport(0,0,ao_w,ao_h);
        glUseProgram(prog_filter);
        u2f(prog_filter,0,1.f/ao_w,1.f/ao_h);
        u4f(prog_filter,1,cam[4],cam[5],cam[6],cam[7]);
        glBindTextureUnit(0,scene_dep);glBindSampler(0,0);
        glBindTextureUnit(1,ao_col);glBindSampler(1,0);
        glDrawArrays(GL_TRIANGLES,0,3);
        if(GLenum err=glGetError();err!=GL_NO_ERROR){
            failed=true;rt_log("TLS_SSAO_V08 DISABLED: AO filter GL error=0x%X",(unsigned)err);
            glBindVertexArray(vao);return false;
        }
    }
    // GL blending changes each existing MSAA RGB sample IN PLACE, so 2x/4x/8x
    // edges are NOT flattened into a single-sample blit. RGB only; alpha/depth
    // and the original GX shader cache remain unchanged.
    glBindFramebuffer(GL_FRAMEBUFFER,tls_msaa_v1::draw_fbo());
    glViewport(0,0,efb_w,efb_h);
    glDisable(GL_SCISSOR_TEST);glDisable(GL_DEPTH_TEST);glDisable(GL_STENCIL_TEST);
    glDisable(GL_COLOR_LOGIC_OP);glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_FALSE);
    glEnable(GL_BLEND);glBlendEquation(GL_FUNC_ADD);
    if(mode()==1)glBlendFuncSeparate(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,GL_ZERO,GL_ONE);
    else glBlendFuncSeparate(GL_ZERO,GL_SRC_COLOR,GL_ZERO,GL_ONE);
    glUseProgram(prog_blend);
    u2f(prog_blend,0,1.f/efb_w,1.f/efb_h);
    glProgramUniform1i(prog_blend,1,mode());
    u4f(prog_blend,2,cam[4],cam[5],cam[6],cam[7]);
    glBindTextureUnit(0,scene_dep);glBindSampler(0,0);
    if(mode()==2){glBindTextureUnit(1,filter_col);glBindSampler(1,0);}
    glBindVertexArray(empty_vao);glDrawArrays(GL_TRIANGLES,0,3);
    glBindVertexArray(vao);
    if(GLenum err=glGetError();err!=GL_NO_ERROR){
        // Do not retry or affect the next frame. Source and EXE rollback are
        // provided by the installer; leave the base renderer running.
        failed=true;rt_log("TLS_SSAO_V08 DISABLED: scene blend GL error=0x%X",(unsigned)err);
        return false;
    }
    applied=true;
    if(successful_frames<8||cnt.frames%300==0)rt_log("TLS_SSAO_V08 LATE_APPLIED frame=%llu mode=%s eligible_draws=%u efb=%dx%d msaa_fbo=%u",
        (unsigned long long)cnt.frames,mode()==1?"mask":"preview",eligible,efb_w,efb_h,
        (unsigned)tls_msaa_v1::draw_fbo());
    ++successful_frames;
    return true;
}
static void begin_frame(){
    if(frame==cnt.frames)return;
    // Detect a frame with perspective draws AFTER the 3D->2D boundary. Avoid
    // applying experimental AO in all subsequent frames of such a sequence.
    if(frame!=~uint64_t(0)&&redraw_hits){
        suspicious_frame=true;
        if(late_redraw_frames++<5)rt_log("TLS_SSAO_V08 WARNING: late 3D redraws=%u after scene boundary frame=%llu; disabling AO for this session",
            redraw_hits,(unsigned long long)frame);
    }
    frame=cnt.frames;snapped=false;have_cam=false;dirty_after_snapshot=false;
    applied=false;eligible=0;clear_hits=0;redraw_hits=0;
}
static void mark_thp_frame(){if(mode())thp_copies=3;}
static void on_clear(){if(mode()&&snapped){dirty_after_snapshot=true;++clear_hits;}}
static void before_draw(){
    if(!mode()||failed)return;
    begin_frame();
    const bool perspective=xf[0x1026]==0;
    const bool depth_write=(bp[0x40]&0x10)!=0;
    const bool opaque=(bp[0x41]&1)==0;
    if(snapped&&perspective&&depth_write&&opaque){
        dirty_after_snapshot=true;++redraw_hits;return;
    }
    if(perspective&&depth_write&&opaque&&!snapped){
        float test[10]={fx(0x1020),fx(0x1021),fx(0x1022),fx(0x1023),fx(0x1024),fx(0x1025),
                        fx(0x101C)/16777216.0f,fx(0x101F)/16777216.0f,
                        fx(0x101A)<0.f?-1.f:1.f,fx(0x101B)<0.f?-1.f:1.f};
        bool good=std::fabs(test[0])>0.001f&&std::fabs(test[2])>0.001f&&
                  std::fabs(test[5])>0.0000001f&&std::fabs(test[6])>0.0000001f;
        for(float v:test)good=good&&std::isfinite(v);
        if(good){std::copy(test,test+10,cam);have_cam=true;++eligible;}
    } else if(!perspective&&!snapped&&have_cam&&eligible>=20){
        if(suspicious_frame||thp_copies){
            if(skipped_frames++<6)rt_log("TLS_SSAO_V08 SKIP frame=%llu suspicious=%d thp=%u",
                 (unsigned long long)cnt.frames,(int)suspicious_frame,thp_copies);
            snapped=true;return;
        }
        if(!init_scene())return;
        tls_msaa_v1::resolve();
        glDisable(GL_SCISSOR_TEST);
        glBlitNamedFramebuffer(efb_fbo,scene_fbo,0,0,efb_w,efb_h,
            0,0,efb_w,efb_h,GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT,GL_NEAREST);
        if(GLenum err=glGetError();err!=GL_NO_ERROR){
            failed=true;rt_log("TLS_SSAO_V08 DISABLED: scene copy error=0x%X",(unsigned)err);return;
        }
        snapped=true;
        // V05: capture depth now, but DO NOT tint the EFB yet. The game still
        // uses its upper-left corner as a temporary 160x112 postprocess region.
    }
    // Verified F9 frame 3670: three EFB clears occur during postprocessing,
    // final composite draw 1174240 has BP40=0x0F / BP41=0x3438, and the
    // FIRST HUD overlay draw 1174241 has BP40=0x0E / BP41=0x04B9.
    // Depth captures 0011..0047 are BIT-IDENTICAL, so saved scene depth is
    // still valid at this transition. Never substitute a broad 2D heuristic.
    if(snapped && !applied && !perspective && have_cam && eligible>=20 &&
       clear_hits>=3 && redraw_hits==0 && thp_copies==0 && !suspicious_frame &&
       (bp[0x40]&0x1F)==0x0E && bp[0x41]==0x0004B9){
        apply_at_scene_boundary();
    }
}
static void finish_xfb(const Tex&,int,int,int,int){
    if(!mode())return;
    if(thp_copies)--thp_copies;
    if(cnt.frames>=300 && cnt.frames%300==0)
        rt_log("TLS_SSAO_V08 FRAME frame=%llu applied=%d draws=%u clears_after=%u redraws_after=%u thp=%u failed=%d",
            (unsigned long long)cnt.frames,(int)applied,eligible,clear_hits,redraw_hits,thp_copies,(int)failed);
}
} // namespace tls_ssao_experiment_v0
