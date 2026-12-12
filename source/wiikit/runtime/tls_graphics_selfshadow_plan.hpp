#pragma once
// Backend-independent CPU portion of the original TLS self-shadow v3.
// The protected OpenGL reference file remains untouched. This planner does
// not execute GPU draws. It preserves the original grouping, limits, light
// selection, copy eligibility and visibility parameters for future adapters.
#include "video.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>
namespace tls_graphics::shadow {
inline constexpr int SMAP=1024;
inline constexpr size_t MAX_VERTS=262144, MAX_GROUP_VERTS=65536;
inline constexpr unsigned MAX_GROUPS=12;
inline constexpr float strength[]={0.09f,0.16f,0.24f};
struct Vertex { float eye[3],pixel[2],clipz,clipw; };
static_assert(sizeof(Vertex)==28);
struct DrawInfo {size_t begin,end;uint64_t run;bool skinned,have_light;float light[3];};
struct Group {size_t begin,end;uint32_t draw_count;float dir[3];float minU,minV,invSpan,maxZ,invZ,biasWorld;};
struct Plan {std::vector<Vertex> vertices;std::vector<Group> groups;int copy_x=0,copy_y=0,copy_w=0,copy_h=0;unsigned strength_index=1;};
class Capture {
    bool overflow=false,break_run=true;
    uint64_t run_id=0;uint32_t last_family=0;
    std::vector<Vertex> vertices;
    std::vector<DrawInfo> draws;
    static int s10(uint32_t x){return int(x&0x1ffu)-int(x&0x200u);}
public:
    void reset(){draws.clear();vertices.clear();overflow=false;break_run=true;}
void capture(uint8_t prim,uint8_t vflags,const uint8_t* pieces,uint32_t npieces,
                 const uint32_t* bp,const uint32_t* xf,uint32_t maps,const uint64_t* map_src) {
    auto terminate_run=[this](){break_run=true;};
    if(overflow) return;
    if(!pieces || !bp || !xf || !map_src){terminate_run();return;}
    auto fx=[&](uint32_t a){float v;std::memcpy(&v,xf+a,4);return v;};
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
    std::vector<Vertex> tmp;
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

Plan finish_xfb(int copy_x,int copy_y,int copy_w,int copy_h,int xfb_w,int xfb_h,int scale,bool protected_thp){
    struct AutoClear{Capture& self;~AutoClear(){self.reset();}} clear{*this};
    Plan result;result.copy_x=copy_x;result.copy_y=copy_y;result.copy_w=copy_w;result.copy_h=copy_h;
    if(protected_thp||overflow||draws.empty()||copy_w<=0||copy_h<=0||scale<1||scale>6||
       copy_x<0||copy_y<0||copy_x>640||copy_y>528||copy_w>640-copy_x||copy_h>528-copy_y||
       xfb_w!=copy_w*scale||xfb_h!=copy_h*scale)return result;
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
        Group out{run.begin,run.end,run.draw_count,{L[0],L[1],L[2]},minU,minV,invSpan,maxZ,invZ,std::clamp(span*0.0008f,0.008f,0.25f)};
        result.groups.push_back(out);
    }
    if(!result.groups.empty())result.vertices.swap(vertices);
    return result;
}
};
} // namespace tls_graphics::shadow
