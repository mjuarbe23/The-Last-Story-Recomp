#pragma once
#include "tls_graphics_utility_shaders.hpp"
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
namespace tls_graphics::utility {
struct Size {uint32_t w=0,h=0; bool operator==(Size b)const{return w==b.w&&h==b.h;} bool operator!=(Size b)const{return !(*this==b);}};
struct Settings {bool fxaa=false,cas=false,staging=false,smaa=false; int fsr=0,cas_strength=50,rcas_strength=30;};
struct Step {Pass pass=Pass::FXAA; Size output{};};
struct Plan {Size input{},output{};std::array<Step,3> steps{};unsigned count=0; int cas_strength=50;float rcas_sharp=1;};
// Mirrors the established GL presentation precedence: SMAA, then FXAA,
// then staging/FSR/CAS. Do not silently combine mutually exclusive paths.
inline Plan make_plan(Size out,Settings s){
    if(!out.w||!out.h||out.w>INT32_MAX||out.h>INT32_MAX)throw std::invalid_argument("invalid utility dimensions");
    Plan p{};p.input=p.output=out;p.cas_strength=std::clamp(s.cas_strength,0,100);
    p.rcas_sharp=std::exp2(-2.f*(1.f-std::clamp(s.rcas_strength,0,100)/100.f));
    auto add=[&](Pass pass){p.steps.at(p.count++)={pass,out};};
    if(s.smaa){add(Pass::SMAA_EDGE);add(Pass::SMAA_WEIGHT);add(Pass::SMAA_BLEND);return p;}
    if(s.fxaa){add(Pass::FXAA);return p;}
    if(!s.staging)return p;
    if(s.fsr<0||s.fsr>4)throw std::invalid_argument("invalid FSR quality");
    if(s.fsr){constexpr float ratio[]={1.f,1.3f,1.5f,1.7f,2.f};
      p.input={std::clamp(uint32_t(std::lround(out.w/ratio[s.fsr])),1u,out.w),std::clamp(uint32_t(std::lround(out.h/ratio[s.fsr])),1u,out.h)};
      add(Pass::EASU);add(Pass::RCAS);
    }
    if(s.cas)add(Pass::CAS);
    return p;
}
// Target indices 0=input, 1=edge, 2=weight, 3=output; 4/5=immutable area/search LUTs.
// This contract is shared; APIs bind these logical resources, not each other's handles.
inline std::array<unsigned,3> sampled_targets(Pass pass,unsigned step){
    if(pass==Pass::SMAA_EDGE)return {0,0,0};
    if(pass==Pass::SMAA_WEIGHT)return {1,4,5};
    if(pass==Pass::SMAA_BLEND)return {0,2,0};
    return {step,step,step};
}
inline bool uses_smaa(const Plan& p){return p.count==3&&p.steps[0].pass==Pass::SMAA_EDGE;}
// OpenGL SMAA runs bottom-row-first. Flip the image at both presentation
// boundaries, never the LUTs; this preserves directional search behavior.
inline int32_t smaa_y(int32_t edge,uint32_t height){return int32_t(height)-edge;}
struct Params {std::array<uint32_t,4> words{};uint32_t bytes=0;};
inline Params parameters(Pass pass,Size input,Size output,const Plan& p){
    Params result{};
    switch(pass){case Pass::FXAA:case Pass::SMAA_EDGE:case Pass::SMAA_WEIGHT:case Pass::SMAA_BLEND:break;case Pass::CAS:result.words[0]=uint32_t(p.cas_strength);result.bytes=4;break;
    case Pass::EASU:result.words={input.w,input.h,output.w,output.h};result.bytes=16;break;
    case Pass::RCAS:static_assert(sizeof(float)==4);std::memcpy(result.words.data(),&p.rcas_sharp,4);result.bytes=4;break;}
    return result;
}
}
