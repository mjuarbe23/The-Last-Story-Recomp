// TLS SELF SHADOW V3 — dynamically grouped skinned-geometry receiver.
// Groups consecutive compatible draws. Each accepted group must include
// multiple matrices inside multiple draw batches (a skeletal-mesh signal).
// Never combines the scene into a global shadow map and never matches shaders.
// Uses depth-verified XFB overlay; original GX rendering remains unchanged.
// A safe bounded approximation, NOT an actor-ID or physical-light guarantee.
// Default/off = original output. V1 launcher environment and keys retained.
// Included once within video.cpp's anonymous namespace, after GL helpers.
namespace tls_selfshadow_v1 {

static bool requested() {
    static const bool enable = [] {
        const char *s=std::getenv("TLS_SELF_SHADOW_V1");
        return s && std::strcmp(s,"1")==0;
    }();
    return enable;
}
static bool on=true, failed=false;
static int strength_level=1;
static constexpr float strength[] = {0.09f, 0.16f, 0.24f};
static constexpr int SMAP=1024;
static constexpr size_t MAX_VERTS=262144; // total CPU staging budget, ~7 MiB
static constexpr size_t MAX_GROUP_VERTS=65536; // per-object pass budget
static constexpr unsigned MAX_GROUPS=12;
static bool overflow=false;
static uint64_t run_id=0;
static bool break_run=true;
static uint32_t last_family=0;

struct Vertex { float eye[3], pixel[2], clipz, clipw; };
static_assert(sizeof(Vertex)==28,"TLS self-shadow vertex size");
static std::vector<Vertex> vertices;
struct DrawInfo {
    size_t begin,end;
    uint64_t run;
    bool skinned,have_light;
    float light[3];
};
static std::vector<DrawInfo> draws;
static GLuint vao_ss=0, vbo_ss=0, light_fbo=0, light_depth=0, light_color=0;
static GLuint xfb_fbo=0, xfb_depth=0, light_prog=0, receiver_depth_prog=0, receiver_prog=0;
static int xfb_w=0,xfb_h=0;

// All three shaders use the SAME light basis, fixed in camera space.
// This is NOT claimed to be the game's world-space light direction.
static constexpr const char* LIGHT_VS=R"SS(#version 450 core
layout(location=0) in vec3 eye;
layout(location=0) uniform float u_minU;
layout(location=1) uniform float u_minV;
layout(location=2) uniform float u_invSpan;
layout(location=3) uniform float u_maxZ;
layout(location=4) uniform float u_invDepthSpan;
layout(location=11) uniform float u_lightX;
layout(location=12) uniform float u_lightY;
layout(location=13) uniform float u_lightZ;
vec3 lightVector(){ return normalize(vec3(u_lightX,u_lightY,u_lightZ)); }
void main() {
 vec3 L=lightVector();
 vec3 R=normalize(cross(L,abs(L.y)>.94?vec3(1.,0.,0.):vec3(0.,1.,0.)));
 vec3 U=cross(L,R);
 vec2 xy=(vec2(dot(eye,R)-u_minU,dot(eye,U)-u_minV)*u_invSpan)*2.-1.;
 float z=(u_maxZ-dot(eye,L))*u_invDepthSpan;
 gl_Position=vec4(xy,z,1.);
}
)SS";
static constexpr const char* DEPTH_FS=R"SS(#version 450 core
layout(location=0) out vec4 col;
void main(){col=vec4(1.);}
)SS";
static constexpr const char* RECEIVER_VS=R"SS(#version 450 core
layout(location=0) in vec3 eye;
layout(location=1) in vec2 pixel;
layout(location=2) in float clipz;
layout(location=3) in float clipw;
layout(location=5) uniform float u_copyX;
layout(location=6) uniform float u_copyY;
layout(location=7) uniform float u_invCopyW;
layout(location=8) uniform float u_invCopyH;
out vec3 eyeFrag;
void main() {
 eyeFrag=eye;
 vec2 ndc=2.*(pixel-vec2(u_copyX,u_copyY))*vec2(u_invCopyW,u_invCopyH)-1.;
 gl_Position=vec4(ndc*clipw,clipz,clipw);
}
)SS";
static constexpr const char* RECEIVER_FS=R"SS(#version 450 core
layout(binding=7) uniform sampler2D lightDepth;
layout(binding=6) uniform sampler2D efbDepth;
layout(location=0) uniform float u_minU;
layout(location=1) uniform float u_minV;
layout(location=2) uniform float u_invSpan;
layout(location=3) uniform float u_maxZ;
layout(location=4) uniform float u_invDepthSpan;
layout(location=9) uniform float u_strength;
layout(location=10) uniform float u_biasWorld;
layout(location=11) uniform float u_lightX;
layout(location=12) uniform float u_lightY;
layout(location=13) uniform float u_lightZ;
layout(location=14) uniform float u_efbOffsetX;
layout(location=15) uniform float u_efbOffsetY;
layout(location=16) uniform float u_depthTolerance;
vec3 lightVector(){ return normalize(vec3(u_lightX,u_lightY,u_lightZ)); }
in vec3 eyeFrag;
layout(location=0) out vec4 col;
void main() {
 // Only shade pixels which still contain the geometry rendered in the EFB.
 // The XFB may contain HUD or post effects that do not write depth, so the
 // depth test is not a guarantee that a later HUD overlay is unaffected.
 ivec2 ep=ivec2(gl_FragCoord.xy)+ivec2(u_efbOffsetX,u_efbOffsetY);
 if(any(lessThan(ep,ivec2(0))) || any(greaterThanEqual(ep,textureSize(efbDepth,0)))) discard;
 float originalZ=texelFetch(efbDepth,ep,0).r;
 if(originalZ>=0.999999 || abs(originalZ-gl_FragCoord.z)>u_depthTolerance) discard;
 vec3 L=lightVector();
 vec3 R=normalize(cross(L,abs(L.y)>.94?vec3(1.,0.,0.):vec3(0.,1.,0.)));
 vec3 U=cross(L,R);
 vec2 uv=vec2(dot(eyeFrag,R)-u_minU,dot(eyeFrag,U)-u_minV)*u_invSpan;
 if(any(lessThan(uv,vec2(0.))) || any(greaterThan(uv,vec2(1.)))) discard;
 float z=(u_maxZ-dot(eyeFrag,L))*u_invDepthSpan;
 float bias=u_biasWorld*u_invDepthSpan;
 // Small, native shadow-map PCF, unlike yesterday's broad silhouette blur.
 float occluded=0.;
 vec2 stepTex=1./vec2(textureSize(lightDepth,0));
 for(int y=0;y<2;y++)for(int x=0;x<2;x++) {
  vec2 at=clamp(uv+(vec2(x,y)-0.5)*stepTex,0.5*stepTex,vec2(1.)-0.5*stepTex);
  occluded+=z>texture(lightDepth,at).r+bias?0.25:0.;
 }
 if(occluded<0.001)discard;
 col=vec4(0.,0.,0.,u_strength*occluded);
}
)SS";

static bool init() {
    if(!requested() || failed)return false;
    if(light_prog)return true;
    light_prog=link(LIGHT_VS,DEPTH_FS);
    receiver_depth_prog=link(RECEIVER_VS,DEPTH_FS);
    receiver_prog=link(RECEIVER_VS,RECEIVER_FS);
    if(!light_prog || !receiver_depth_prog || !receiver_prog) {
        failed=true;rt_log("TLS_SELF_SHADOW_V3 FALLBACK shader compile/link failed");return false;
    }
    glCreateTextures(GL_TEXTURE_2D,1,&light_depth);
    glCreateTextures(GL_TEXTURE_2D,1,&light_color);
    glTextureStorage2D(light_depth,1,GL_DEPTH_COMPONENT32F,SMAP,SMAP);
    glTextureStorage2D(light_color,1,GL_RGBA8,SMAP,SMAP);
    glTextureParameteri(light_depth,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTextureParameteri(light_depth,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTextureParameteri(light_depth,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTextureParameteri(light_depth,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glCreateFramebuffers(1,&light_fbo);
    glNamedFramebufferTexture(light_fbo,GL_DEPTH_ATTACHMENT,light_depth,0);
    glNamedFramebufferTexture(light_fbo,GL_COLOR_ATTACHMENT0,light_color,0);
    glCreateFramebuffers(1,&xfb_fbo);
    glCreateBuffers(1,&vbo_ss);
    glNamedBufferStorage(vbo_ss,(GLsizeiptr)(MAX_VERTS*sizeof(Vertex)),nullptr,GL_DYNAMIC_STORAGE_BIT);
    glCreateVertexArrays(1,&vao_ss);
    glVertexArrayVertexBuffer(vao_ss,0,vbo_ss,0,sizeof(Vertex));
    struct A {int loc,n;size_t off;} as[]={
        {0,3,offsetof(Vertex,eye)},{1,2,offsetof(Vertex,pixel)},
        {2,1,offsetof(Vertex,clipz)},{3,1,offsetof(Vertex,clipw)}};
    for(const A&a:as) {
        glEnableVertexArrayAttrib(vao_ss,a.loc);
        glVertexArrayAttribFormat(vao_ss,a.loc,a.n,GL_FLOAT,GL_FALSE,(GLuint)a.off);
        glVertexArrayAttribBinding(vao_ss,a.loc,0);
    }
    if(glCheckNamedFramebufferStatus(light_fbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE){
        failed=true;rt_log("TLS_SELF_SHADOW_V3 FALLBACK light framebuffer incomplete");return false;
    }
    rt_log("TLS_SELF_SHADOW_V3 READY map=1024x1024 selection=grouped-skinned-matrices visibility=EFB-depth; no shader hashes");
    return true;
}

static bool target(const Tex& xfb) {
    if(!xfb.name || xfb.w<=0 || xfb.h<=0 || xfb.w>8192 || xfb.h>8192)return false;
    if(!xfb_depth || xfb_w!=xfb.w || xfb_h!=xfb.h) {
        if(xfb_depth)glDeleteTextures(1,&xfb_depth);
        glCreateTextures(GL_TEXTURE_2D,1,&xfb_depth);
        glTextureStorage2D(xfb_depth,1,GL_DEPTH_COMPONENT32F,xfb.w,xfb.h);
        xfb_w=xfb.w;xfb_h=xfb.h;
    }
    glNamedFramebufferTexture(xfb_fbo,GL_DEPTH_ATTACHMENT,xfb_depth,0);
    glNamedFramebufferTexture(xfb_fbo,GL_COLOR_ATTACHMENT0,xfb.name,0);
    if(glCheckNamedFramebufferStatus(xfb_fbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) {
        failed=true;rt_log("TLS_SELF_SHADOW_V3 FALLBACK output framebuffer incomplete");return false;
    }
    return true;
}

static void capture(uint8_t prim,uint8_t vflags,const uint8_t* pieces,uint32_t npieces) {
    auto terminate_run=[](){break_run=true;};
    if(!requested() || !on || overflow) return;
    if(prim!=0x90 && prim!=0x98 && prim!=0xA0 && prim!=0x80 && prim!=0x88) {
        terminate_run();return;
    }
    // This is a candidate gate, not a character/material whitelist. Require
    // vertex normals and lit, depth-writing opaque perspective geometry.
    const uint32_t zm=bp[0x40],cm=bp[0x41];
    if((vflags & (VTX_COL0|VTX_NRM))!=(VTX_COL0|VTX_NRM) ||
       !(zm&1u) || !(zm&(1u<<4)) || (cm&3u) || !(cm&(1u<<3)) ||
       xf[0x1026]!=0 || (xf[0x1009]&3u)==0 || (bp[0x00]>>14&3u)==3u) {
        terminate_run();return;
    }
    const uint32_t maps=used_maps();
    if(!maps) {terminate_run();return;}
    for(int m=0;m<8;++m) if((maps>>m&1u) && (map_src[m]>>32)) {
        // Game EFB copies are often silhouettes, bloom, projected decals.
        terminate_run();return;
    }
    const int offx=s10(bp[0x59])*2,offy=s10(bp[0x59]>>10)*2;
    const float pw=std::fabs(fx(0x101A)),ph=std::fabs(fx(0x101B));
    const float vx=fx(0x101D)-pw-(float)offx,vy=fx(0x101E)-ph-(float)offy;
    const float p0=fx(0x1020),p1=fx(0x1021),p2=fx(0x1022),p3=fx(0x1023),p4=fx(0x1024),p5=fx(0x1025);
    const float zr=fx(0x101C)/16777216.0f,zf=fx(0x101F)/16777216.0f;
    if(!std::isfinite(vx)||!std::isfinite(vy)||!std::isfinite(pw)||!std::isfinite(ph) ||
       pw<1.0f || ph<1.0f) {terminate_run();return;}
    // Group by *live GX state family*, never by shader hash, program number,
    // actor name, TEV-stage whitelist or level. A family change separates
    // objects rather than leaking geometry into another character's map.
    const uint32_t family= (uint32_t)((bp[0x00]>>10&15u)+1u) |
                           (maps<<5) | ((xf[0x1009]&3u)<<14) | ((uint32_t)vflags<<17);
    if(break_run || family!=last_family) ++run_id;
    break_run=false;last_family=family;
    DrawInfo d{};
    d.begin=vertices.size();d.run=run_id;
    // GX light0 stores a *position*, not a unit direction (gxshader.cpp).
    // Convert it to a local vector from this skeletal group's center below.
    // If invalid, skip rather than synthesizing an unrelated light.
    const uint32_t channel=xf[0x100E];
    if((channel&2u) && (channel&4u)) {
        const float a=fx(0x60A),b=fx(0x60B),c=fx(0x60C);
        const double mag=std::sqrt((double)a*a+(double)b*b+(double)c*c);
        if(std::isfinite(mag) && mag>0.1 && mag<1e24) {
            d.have_light=true;
            d.light[0]=a;d.light[1]=b;d.light[2]=c;
        }
    }
    static std::vector<Vertex> tmp;
    uint64_t matrices_seen=0; // GX position-matrix slots are often 0,3,..,27
    for(uint32_t piece=0;piece<npieces;++piece) {
        uint32_t n=0;std::memcpy(&n,pieces,4);pieces+=4;
        const uint8_t* vin=pieces;
        pieces+=(size_t)n*sizeof(GVtx);
        if(n<3)continue;
        const size_t max_tri=prim==0x90 ? n/3 : prim==0x98 ? n-2 :
                             prim==0xA0 ? n-2 : (n/4)*2;
        if(max_tri>MAX_VERTS/3 || vertices.size()>MAX_VERTS-3*max_tri) {
            overflow=true;vertices.clear();draws.clear();terminate_run();return;
        }
        tmp.resize(n);
        bool valid=true;
        for(uint32_t k=0;k<n;++k){
            GVtx s;std::memcpy(&s,vin+(size_t)k*sizeof(GVtx),sizeof(s));
            if(s.mtx[0]<64) matrices_seen|=1ull<<s.mtx[0];
            const uint32_t m=(uint32_t)s.mtx[0]*4u;
            if(m+11>=0x1058u) {valid=false;break;}
            Vertex &v=tmp[k];
            for(int r=0;r<3;++r) v.eye[r] = fx(m+4*r)*s.pos[0] + fx(m+4*r+1)*s.pos[1]
                 + fx(m+4*r+2)*s.pos[2] + fx(m+4*r+3);
            const float X=v.eye[0],Y=v.eye[1],Z=v.eye[2];
            const float w=-Z;
            if(!std::isfinite(w)||w<0.001f) {valid=false;break;}
            float cx=p0*X+p1*Z;
            float cy=p2*Y+p3*Z;
            float cz=p4*Z+p5;
            cz=w*zf+cz*zr;
            if(fx(0x101A)<0)cx=-cx;
            if(fx(0x101B)<0)cy=-cy;
            v.pixel[0]=vx+pw*(cx/w+1.0f);
            v.pixel[1]=vy+ph*(cy/w+1.0f);
            v.clipz=cz;v.clipw=w;
            if(!std::isfinite(v.pixel[0]) || !std::isfinite(v.pixel[1]) ||
               !std::isfinite(cz) || std::fabs(X)>1000000 || std::fabs(Y)>1000000 || std::fabs(Z)>1000000){
                valid=false;break;
            }
        }
        if(!valid)continue;
        auto triangle=[&](uint32_t a,uint32_t b,uint32_t c) {
            vertices.push_back(tmp[a]);vertices.push_back(tmp[b]);vertices.push_back(tmp[c]);
        };
        if(prim==0x90)for(uint32_t i=0;i+2<n;i+=3)triangle(i,i+1,i+2);
        else if(prim==0x98)for(uint32_t i=0;i+2<n;++i)
            if(i&1)triangle(i+1,i,i+2);else triangle(i,i+1,i+2);
        else if(prim==0xA0)for(uint32_t i=1;i+1<n;++i)triangle(0,i,i+1);
        else for(uint32_t i=0;i+3<n;i+=4){triangle(i,i+1,i+2);triangle(i,i+2,i+3);}
    }
    d.end=vertices.size();
    // Two independent indices within a draw are the basic skinning seed.
    // The group needs multiple such seeds; individual rigid attachments are
    // then kept only if contiguous with the seeded skeleton's draw family.
    d.skinned=(matrices_seen & (matrices_seen-1u))!=0;
    if(d.end>d.begin)draws.push_back(d);
}

static void common_uniforms(GLuint prog,float minU,float minV,float invSpan,float maxZ,float invZ,const float lightDir[3]) {
    glProgramUniform1f(prog,0,minU);glProgramUniform1f(prog,1,minV);
    glProgramUniform1f(prog,2,invSpan);glProgramUniform1f(prog,3,maxZ);
    glProgramUniform1f(prog,4,invZ);
    glProgramUniform1f(prog,11,lightDir[0]);
    glProgramUniform1f(prog,12,lightDir[1]);
    glProgramUniform1f(prog,13,lightDir[2]);
}

// Called ONLY after the normal EFB->XFB copy: applies the optional shadow into
// the copied XFB, not the EFB or any GX-program texture. Clear collection on
// every XFB copy, even when disabled or after a guarded fallback.
// TLS_THP_SHADOW_GUARD_V1: the Wii THP SDK draw reports its work in FIFO
// order. Skip the self-shadow XFB overlay for the THP frame and the next two
// copies (covers 30-fps THP drawn under a faster VI and short frame repeats).
// This never changes the original GX color/depth or the video decoder.
static unsigned thp_guard_copies = 0;
static void mark_thp_frame() { thp_guard_copies = 3; }
static bool thp_guard_enabled() {
    static const bool yes = [] {
        const char* e = std::getenv("TLS_SELF_SHADOW_THP_GUARD");
        return !e || std::strcmp(e, "0") != 0;
    }();
    return yes;
}
static void finish_xfb(const Tex& xfb,int copy_x,int copy_y,int copy_w,int copy_h) {
    // Release the capture on *every* XFB copy, even when feature is disabled.
    struct AutoClear {~AutoClear(){draws.clear();vertices.clear();overflow=false;break_run=true;}} auto_clear;
    const bool is_thp = thp_guard_enabled() && thp_guard_copies != 0;
    if (thp_guard_copies) --thp_guard_copies;
    if (is_thp) {
        // The clean EFB->XFB blit has already happened. Critically, the
        // AutoClear above still runs: no captured geometry leaks to gameplay.
        static uint64_t skipped = 0;
        if (requested() && on && (++skipped <= 3 || skipped % 300 == 0))
            rt_log("TLS_SELF_SHADOW_V3 THP_SKIP xfb=%llu", (unsigned long long)cnt.frames);
        return;
    }

    if(!requested() || !on || overflow || draws.empty() || copy_w<=0 || copy_h<=0 ||
       copy_x<0 || copy_y<0 || copy_x+copy_w>EFB_W || copy_y+copy_h>EFB_H ||
       xfb.w!=copy_w*S || xfb.h!=copy_h*S) return;

    // Derive bounded runs from skeletal matrix usage and contiguous GX draw
    // families. Do not construct a global scene map or infer character IDs.
    struct Run {size_t begin,end;uint32_t draw_count,seed_count;float dir[3];bool light;};
    std::vector<Run> accepted;
    for(size_t i=0;i<draws.size();) {
        size_t j=i+1;
        while(j<draws.size() && draws[j].run==draws[i].run) ++j;
        const size_t first=draws[i].begin,last=draws[j-1].end,vert_count=last-first;
        unsigned skin_seeds=0;
        float light[3]={0,0,0}; bool lit=false,light_consistent=true;
        for(size_t d=i;d<j;++d) {
            if(draws[d].skinned)++skin_seeds;
            if(draws[d].have_light) {
                if(!lit) {for(int k=0;k<3;++k)light[k]=draws[d].light[k];lit=true;}
                else {
                    const double dx=(double)light[0]-draws[d].light[0];
                    const double dy=(double)light[1]-draws[d].light[1];
                    const double dz=(double)light[2]-draws[d].light[2];
                    const double magnitude=std::sqrt((double)light[0]*light[0]+(double)light[1]*light[1]+(double)light[2]*light[2]);
                    if(std::sqrt(dx*dx+dy*dy+dz*dz)>std::max(0.1,magnitude*0.15))light_consistent=false;
                }
            }
        }
        if(j-i>=4 && skin_seeds>=2 && skin_seeds*4 >= j-i &&
           vert_count>=90 && vert_count<=MAX_GROUP_VERTS &&
           lit && light_consistent && accepted.size()<MAX_GROUPS) {
            float minX=1e30f,minY=1e30f,maxX=-1e30f,maxY=-1e30f;
            float minZ=1e30f,maxZ=-1e30f;
            float minEyeX=1e30f,maxEyeX=-1e30f,minEyeY=1e30f,maxEyeY=-1e30f;
            for(size_t v=first;v<last;++v) {
                const Vertex& p=vertices[v];
                minX=std::min(minX,p.pixel[0]);maxX=std::max(maxX,p.pixel[0]);
                minY=std::min(minY,p.pixel[1]);maxY=std::max(maxY,p.pixel[1]);
                minZ=std::min(minZ,p.eye[2]);maxZ=std::max(maxZ,p.eye[2]);
                minEyeX=std::min(minEyeX,p.eye[0]);maxEyeX=std::max(maxEyeX,p.eye[0]);
                minEyeY=std::min(minEyeY,p.eye[1]);maxEyeY=std::max(maxEyeY,p.eye[1]);
            }
            // Refuse view-spanning geometry and far depth ranges. This
            // intentionally fails closed on ambiguous geometry, not "shadow all".
            if(std::isfinite(minX) && std::isfinite(maxY) &&
               maxX-minX<copy_w*0.70f && maxY-minY<copy_h*0.90f &&
               std::isfinite(minZ) && std::isfinite(maxZ)) {
                Run r{};r.begin=first;r.end=last;r.draw_count=(uint32_t)(j-i);
                r.seed_count=skin_seeds;r.light=lit;
                const double cx=0.5*((double)minEyeX+maxEyeX);
                const double cy=0.5*((double)minEyeY+maxEyeY);
                const double cz=0.5*((double)minZ+maxZ);
                const double vx=(double)light[0]-cx,vy=(double)light[1]-cy,vz=(double)light[2]-cz;
                const double distance=std::sqrt(vx*vx+vy*vy+vz*vz);
                if(std::isfinite(distance) && distance>0.1 && distance<1e24) {
                    r.dir[0]=(float)(vx/distance);r.dir[1]=(float)(vy/distance);r.dir[2]=(float)(vz/distance);
                    accepted.push_back(r);
                }
            }
        }
        i=j;
    }
    if(accepted.empty())return;
    if(!init() || !target(xfb))return;
    glBindVertexArray(vao_ss);
    glDisable(GL_SCISSOR_TEST);glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);glDisable(GL_COLOR_LOGIC_OP);
    glEnable(GL_DEPTH_TEST);glDepthMask(GL_TRUE);
    glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);
    const GLuint receiver_progs[2]={receiver_depth_prog,receiver_prog};
    for(GLuint p:receiver_progs) {
        glProgramUniform1f(p,5,(float)copy_x);glProgramUniform1f(p,6,(float)copy_y);
        glProgramUniform1f(p,7,1.0f/(float)copy_w);glProgramUniform1f(p,8,1.0f/(float)copy_h);
    }
    uint64_t applied_draws=0,applied_tris=0;
    for(const Run& run:accepted) {
        const float* L=run.dir;
        const float refX=std::fabs(L[1])>0.94f?1.f:0.f;
        const float refY=std::fabs(L[1])>0.94f?0.f:1.f;
        float rx=L[1]*0.f-L[2]*refY;
        float ry=L[2]*refX-L[0]*0.f;
        float rz=L[0]*refY-L[1]*refX;
        const float rl=std::sqrt(rx*rx+ry*ry+rz*rz);
        if(!std::isfinite(rl) || rl<0.01f)continue;
        rx/=rl;ry/=rl;rz/=rl;
        const float ux=L[1]*rz-L[2]*ry,uy=L[2]*rx-L[0]*rz,uz=L[0]*ry-L[1]*rx;
        float minU=1e30f,minV=1e30f,minZ=1e30f,maxU=-1e30f,maxV=-1e30f,maxZ=-1e30f;
        for(size_t j=run.begin;j<run.end;++j) {
            const Vertex& v=vertices[j];const float* p=v.eye;
            const float a=rx*p[0]+ry*p[1]+rz*p[2];
            const float b=ux*p[0]+uy*p[1]+uz*p[2];
            const float z=L[0]*p[0]+L[1]*p[1]+L[2]*p[2];
            minU=std::min(minU,a);maxU=std::max(maxU,a);
            minV=std::min(minV,b);maxV=std::max(maxV,b);
            minZ=std::min(minZ,z);maxZ=std::max(maxZ,z);
        }
        const float span=std::max(maxU-minU,maxV-minV)*1.09f;
        const float zSpan=(maxZ-minZ)*1.05f+0.01f;
        if(!std::isfinite(span) || !std::isfinite(zSpan) || span<0.01f || zSpan<0.01f)continue;
        minU-=(span-(maxU-minU))*0.5f;
        minV-=(span-(maxV-minV))*0.5f;
        maxZ+=0.025f*zSpan;
        const float invSpan=1.0f/span,invZ=1.0f/zSpan;
        const GLsizei count=(GLsizei)(run.end-run.begin);
        glNamedBufferSubData(vbo_ss,0,(GLsizeiptr)((size_t)count*sizeof(Vertex)),vertices.data()+run.begin);
        glDepthFunc(GL_LESS);glDepthMask(GL_TRUE);
        glBindFramebuffer(GL_FRAMEBUFFER,light_fbo);
        glViewport(0,0,SMAP,SMAP);
        glClearDepth(1.0);glClear(GL_DEPTH_BUFFER_BIT);
        glUseProgram(light_prog);
        common_uniforms(light_prog,minU,minV,invSpan,maxZ,invZ,L);
        glDrawArrays(GL_TRIANGLES,0,count);
        glBindFramebuffer(GL_FRAMEBUFFER,xfb_fbo);
        glViewport(0,0,xfb.w,xfb.h);
        glDepthMask(GL_TRUE);glClearDepth(1.0);glClear(GL_DEPTH_BUFFER_BIT);
        glUseProgram(receiver_depth_prog);
        glDrawArrays(GL_TRIANGLES,0,count);
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_FALSE);
        glDepthMask(GL_FALSE);glDepthFunc(GL_EQUAL);
        glEnable(GL_BLEND);glBlendEquation(GL_FUNC_ADD);
        glBlendFuncSeparate(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,GL_ZERO,GL_ONE);
        glUseProgram(receiver_prog);
        common_uniforms(receiver_prog,minU,minV,invSpan,maxZ,invZ,L);
        glProgramUniform1f(receiver_prog,9,strength[strength_level]);
        glProgramUniform1f(receiver_prog,10,std::clamp(span*0.0008f,0.008f,0.25f));
        glProgramUniform1f(receiver_prog,16,0.00015f);
        glProgramUniform1f(receiver_prog,14,(float)(copy_x*S));
        glProgramUniform1f(receiver_prog,15,(float)(copy_y*S));
        glBindTextureUnit(6,efb_dep);glBindSampler(6,0);
        glBindTextureUnit(7,light_depth);glBindSampler(7,0);
        glDrawArrays(GL_TRIANGLES,0,count);
        glBindTextureUnit(6,0);glBindTextureUnit(7,0);
        glDisable(GL_BLEND);
        glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);
        glDepthMask(GL_TRUE);
        applied_draws+=run.draw_count;applied_tris+=(uint64_t)count/3;
    }
    glBindVertexArray(vao);
    glDisable(GL_BLEND);glDepthMask(GL_TRUE);glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    const GLenum err=glGetError();
    if(err!=GL_NO_ERROR) {
        failed=true;rt_log("TLS_SELF_SHADOW_V3 FALLBACK GL error 0x%X; disabled",(unsigned)err);
    }
    static uint64_t logs=0;
    if(logs++<6 || logs%300==0)
        rt_log("TLS_SELF_SHADOW_V3 APPLIED frame=%llu groups=%u draws=%llu triangles=%llu map=%d light=GX0-position-minus-group-center",
            (unsigned long long)cnt.frames,(unsigned)accepted.size(),
            (unsigned long long)applied_draws,(unsigned long long)applied_tris,SMAP);
}

static void key(SDL_Scancode scancode) {
    if(!requested())return;
    if(scancode==SDL_SCANCODE_F6){on=!on;rt_log("TLS_SELF_SHADOW_V3 %s",on?"ON":"OFF");}
    else if(scancode==SDL_SCANCODE_F5){strength_level=(strength_level+1)%3;
        rt_log("TLS_SELF_SHADOW_V3 strength=%.2f %s",strength[strength_level],on?"ON":"OFF");}
}

} // namespace tls_selfshadow_v1
