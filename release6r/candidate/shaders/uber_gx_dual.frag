#version 450 core
layout(std140, set = 0, binding = 8) uniform PS {
    ivec4 u_reg[4];       // PREV, C0, C1, C2 as set by the game
    ivec4 u_konst[4];
    ivec4 u_alpha;        // alpha test references, destination alpha value
    vec4 u_texdim[8];     // xy: 1 / (map size * 128); zw: texcoord scale * 128
    ivec4 u_indscale[4];  // indirect stage: coordinate shift s, t
    ivec4 u_indmtx[6];    // indirect matrices, two rows each: (a, b, c, shift)
    ivec4 u_fogi;         // fog: B's magnitude, B's shift, colour (0xRRGGBB), EFB scale
    vec4 u_fogf;          // fog: A, C, the range's centre and half width (EFB pixels)
    vec4 u_fogk[3];       // fog range: the ten k coefficients (and the tenth again)
    uvec4 u_ctrl[18]; // 72 packed uints after the original 512-byte PS block
};
layout(set = 0, binding = 0) uniform sampler2D s0;
layout(set = 0, binding = 1) uniform sampler2D s1;
layout(set = 0, binding = 2) uniform sampler2D s2;
layout(set = 0, binding = 3) uniform sampler2D s3;
layout(set = 0, binding = 4) uniform sampler2D s4;
layout(set = 0, binding = 5) uniform sampler2D s5;
layout(set = 0, binding = 6) uniform sampler2D s6;
layout(set = 0, binding = 7) uniform sampler2D s7;
layout(location = 0) in vec4 v_col0;
layout(location = 1) in vec4 v_col1;
layout(location = 2) in vec3 v_tc[8];
layout(location = 0, index = 0) out vec4 o_col;
layout(location = 0, index = 1) out vec4 o_blend;
ivec4 S(sampler2D s, int map, ivec2 c) {
    // c is in texels * 128; half a unit in, a sample that sits exactly on a
    // texel's edge (common under indirect offsets) picks the texel the
    // hardware's floor would, whatever the float rounding
    return ivec4(round(texture(s, (vec2(c) + 0.5) * u_texdim[map].xy) * 255.0));
}
int idot(ivec3 a, ivec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

uint U(uint a) { return u_ctrl[a >> 2u][a & 3u]; }
ivec4 sample_map(uint map, ivec2 c) {
    switch(map) {
        case 0u:return S(s0,0,c); case 1u:return S(s1,1,c);
        case 2u:return S(s2,2,c); case 3u:return S(s3,3,c);
        case 4u:return S(s4,4,c); case 5u:return S(s5,5,c);
        case 6u:return S(s6,6,c); default:return S(s7,7,c);
    }
}
ivec4 swz(ivec4 v,uint table) {
    uint a=U(64u+2u*table),b=U(65u+2u*table);
    return ivec4(v[a&3u],v[(a>>2u)&3u],v[b&3u],v[(b>>2u)&3u]);
}
const int frac[8]=int[8](255,223,191,159,128,96,64,32);
ivec3 kcolor(uint sel) {
    if(sel<8u)return ivec3(frac[sel]);
    if(sel>=12u&&sel<16u)return u_konst[sel-12u].rgb;
    if(sel>=16u)return ivec3(u_konst[sel&3u][(sel-16u)/4u]);
    return ivec3(0);
}
int kalpha(uint sel) {
    if(sel<8u)return frac[sel];
    if(sel>=16u)return u_konst[sel&3u][(sel-16u)/4u];
    return 0;
}
ivec3 cin(uint sel,ivec4 r[4],ivec4 tex,ivec4 ras,ivec4 konst) {
    if(sel<8u)return (sel&1u)!=0u?r[sel/2u].aaa:r[sel/2u].rgb;
    switch(sel) {
        case 8u:return tex.rgb;case 9u:return tex.aaa;case 10u:return ras.rgb;case 11u:return ras.aaa;
        case 12u:return ivec3(255);case 13u:return ivec3(128);case 14u:return konst.rgb;default:return ivec3(0);
    }
}
int ain(uint sel,ivec4 r[4],ivec4 tex,ivec4 ras,ivec4 konst) {
    if(sel<4u)return r[sel].a;
    return sel==4u?tex.a:sel==5u?ras.a:sel==6u?konst.a:0;
}
int packv(ivec4 v,uint mode) {
    if(mode<2u)return v.r;
    if(mode<4u)return v.r|(v.g<<8);
    return v.r|(v.g<<8)|(v.b<<16);
}
bool cmp(int a,int b,uint op){return (op&1u)!=0u?a==b:a>b;}
ivec3 comb_rgb(uint env,ivec4 ta,ivec4 tb,ivec4 tc,ivec4 td) {
    uint bias=(env>>16u)&3u,op=(env>>18u)&1u,scale=(env>>20u)&3u;
    ivec3 v;
    if(bias!=3u){
        int sh=scale==1u?1:scale==2u?2:0;
        ivec3 a=(td.rgb+ivec3(bias==1u?128:bias==2u?-128:0))<<sh;
        ivec3 b=((((ta.rgb<<8)+(tb.rgb-ta.rgb)*(tc.rgb+(tc.rgb>>7)))<<sh)+ivec3(op!=0u?127:128))>>8;
        v=op!=0u?a-b:a+b;if(scale==3u)v>>=1;
    }else{
        uint mode=scale*2u+op;
        if(mode<6u)v=td.rgb+(cmp(packv(ta,mode),packv(tb,mode),op)?tc.rgb:ivec3(0));
        else v=td.rgb+ivec3(op!=0u?equal(ta.rgb,tb.rgb):greaterThan(ta.rgb,tb.rgb))*tc.rgb;
    }
    return ((env>>19u)&1u)!=0u?clamp(v,ivec3(0),ivec3(255)):clamp(v,ivec3(-1024),ivec3(1023));
}
int comb_a(uint env,ivec4 ta,ivec4 tb,ivec4 tc,ivec4 td) {
    uint bias=(env>>16u)&3u,op=(env>>18u)&1u,scale=(env>>20u)&3u;
    int v;
    if(bias!=3u){
        int sh=scale==1u?1:scale==2u?2:0;
        int a=(td.a+(bias==1u?128:bias==2u?-128:0))<<sh;
        int b=((((ta.a<<8)+(tb.a-ta.a)*(tc.a+(tc.a>>7)))<<sh)+(op!=0u?127:128))>>8;
        v=op!=0u?a-b:a+b;if(scale==3u)v>>=1;
    }else{
        uint mode=scale*2u+op;
        v=td.a+((mode<6u?cmp(packv(ta,mode),packv(tb,mode),op):cmp(ta.a,tb.a,op))?tc.a:0);
    }
    return ((env>>19u)&1u)!=0u?clamp(v,0,255):clamp(v,-1024,1023);
}
bool alpha_cmp(uint op,int a,int refv){
    switch(op){
        case 0u:return false;case 1u:return a<refv;case 2u:return a==refv;case 3u:return a<=refv;
        case 4u:return a>refv;case 5u:return a!=refv;case 6u:return a>=refv;default:return true;
    }
}
const int wrapmask[8]=int[8](0,32767,16383,8191,4095,2047,-1,-1);
int wrap_coord(int c,uint w){return w==0u?c:wrapmask[w]<0?0:c&wrapmask[w];}
void main(){
    uint gen=U(0u), ntg=min(gen&15u,8u), nind=min((gen>>16u)&7u,4u), ntev=((gen>>10u)&15u)+1u;
    ivec4 r[4]=ivec4[4](u_reg[0],u_reg[1],u_reg[2],u_reg[3]);
    ivec4 col0=ivec4(round(v_col0*255.0)),col1=ivec4(round(v_col1*255.0));
    ivec2 uv[8];
    for(uint i=0u;i<8u;++i)uv[i]=i<ntg?ivec2(round((v_tc[i].z==0.0?v_tc[i].xy:v_tc[i].xy/v_tc[i].z)*u_texdim[i].zw)):ivec2(0);
    ivec3 ind[4];
    for(uint i=0u;i<nind;++i){
        uint refv=U(1u)>>(6u*i),mp=refv&7u,tx=(refv>>3u)&7u;
        if(tx>=ntg)tx=0u;
        ind[i]=sample_map(mp,uv[tx]>>u_indscale[i].xy).abg;
    }
    int alphabump=0;
    ivec2 tevcoord=ivec2(0);
    const int amask[4]=int[4](248,224,240,248),fmask[4]=int[4](255,31,15,7),badd[4]=int[4](-128,1,1,1);
    for(uint st=0u;st<ntev;++st){
        uint tref=U(24u+st/2u)>>(12u*(st&1u)),mp=tref&7u,tx=(tref>>3u)&7u,chan=(tref>>7u)&7u;
        bool en=((tref>>6u)&1u)!=0u, has_tc=tx<ntg;
        if(!has_tc)tx=0u;
        uint cmd=U(8u+st),bt=cmd&3u,ifmt=(cmd>>2u)&3u,ibias=(cmd>>4u)&7u,bs=(cmd>>7u)&3u,mid=(cmd>>9u)&15u;
        if(bt<nind){
            if(bs!=0u)alphabump=ind[bt][bs-1u]&amask[ifmt];
            ivec2 tr=ivec2(0);
            if((mid&3u)!=0u){
                ivec3 ic=ind[bt]&ivec3(fmask[ifmt]);
                for(uint k=0u;k<3u;++k)if(((ibias>>k)&1u)!=0u)ic[k]+=badd[ifmt];
                uint mi=2u*((mid&3u)-1u),id=mid>>2u;
                if(id==1u)tr=(uv[tx]*ic.xx)>>8;
                else if(id==2u)tr=(uv[tx]*ic.yy)>>8;
                else tr=ivec2(idot(u_indmtx[mi].xyz,ic),idot(u_indmtx[mi+1u].xyz,ic))>>3;
                int sh=u_indmtx[mi].w;tr=sh>=0?tr>>sh:tr<<-sh;
            }
            ivec2 wrapped=ivec2(wrap_coord(uv[tx].x,(cmd>>13u)&7u),wrap_coord(uv[tx].y,(cmd>>16u)&7u));
            if(((cmd>>20u)&1u)!=0u)tevcoord+=wrapped+tr;else tevcoord=wrapped+tr;
            tevcoord=(tevcoord<<8)>>8;
        }else if(en)tevcoord=has_tc?uv[tx]:ivec2(0);
        uint cenv=U(32u+2u*st),aenv=U(33u+2u*st);
        ivec4 tex=en?swz(sample_map(mp,tevcoord),(aenv>>2u)&3u):ivec4(0),ras=ivec4(0);
        if(chan==0u)ras=swz(col0,aenv&3u);else if(chan==1u)ras=swz(col1,aenv&3u);
        else if(chan==5u)ras=ivec4(alphabump);else if(chan==6u)ras=ivec4(alphabump|(alphabump>>5));
        uint ks=U(64u+st/2u)>>(10u*(st&1u));
        ivec4 konst=ivec4(kcolor((ks>>4u)&31u),kalpha((ks>>9u)&31u));
        ivec4 ta=ivec4(cin((cenv>>12u)&15u,r,tex,ras,konst),ain((aenv>>13u)&7u,r,tex,ras,konst))&255;
        ivec4 tb=ivec4(cin((cenv>>8u)&15u,r,tex,ras,konst),ain((aenv>>10u)&7u,r,tex,ras,konst))&255;
        ivec4 tc=ivec4(cin((cenv>>4u)&15u,r,tex,ras,konst),ain((aenv>>7u)&7u,r,tex,ras,konst))&255;
        ivec4 td=ivec4(cin(cenv&15u,r,tex,ras,konst),ain((aenv>>4u)&7u,r,tex,ras,konst));
        ivec3 rc=comb_rgb(cenv,ta,tb,tc,td);int ra=comb_a(aenv,ta,tb,tc,td);
        r[(cenv>>22u)&3u].rgb=rc;r[(aenv>>22u)&3u].a=ra;
    }
    ivec4 fin=r[0]&255;
    uint at=U(2u),logic=(at>>22u)&3u;
    bool a0=alpha_cmp((at>>16u)&7u,fin.a,u_alpha.x),a1=alpha_cmp((at>>19u)&7u,fin.a,u_alpha.y);
    if(!(logic==0u?(a0&&a1):logic==1u?(a0||a1):logic==2u?(a0!=a1):(a0==a1)))discard;
    uint fsel=(U(4u)>>21u)&7u,quality=U(7u);
    vec3 rgb=vec3(fin.rgb)/255.0;
    if(fsel!=0u){
        uint zc=uint(clamp(gl_FragCoord.z,0.0,1.0)*16777215.0);
        float ze=((U(4u)>>20u)&1u)!=0u?u_fogf.x*float(zc)/16777215.0:u_fogf.x*16777215.0/float(u_fogi.x-int(zc>>uint(u_fogi.y)));
        if(((U(5u)>>10u)&1u)!=0u){
            float off=(gl_FragCoord.x/float(u_fogi.w)-u_fogf.z)/u_fogf.w;
            float fi=clamp(9.0-abs(off)*9.0,0.0,9.0);
            int lo=int(fi),hi=lo+1;
            float k=mix(u_fogk[hi>>2][hi&3],u_fogk[lo>>2][lo&3],float(hi)-fi);
            ze*=sqrt(off*off+k*k)/k;
        }
        float f=clamp(ze-u_fogf.y,0.0,1.0);
        if(fsel==4u)f=1.0-exp2(-8.0*f);else if(fsel==5u)f=1.0-exp2(-8.0*f*f);
        else if(fsel==6u)f=exp2(-8.0*(1.0-f));else if(fsel==7u)f=exp2(-8.0*(1.0-f)*(1.0-f));
        ivec3 fc=ivec3(u_fogi.z>>16,u_fogi.z>>8,u_fogi.z)&255;
        if(quality==0u){int fo=int(f*256.0);rgb=vec3((fin.rgb*(256-fo)+fc*fo)>>8)/255.0;}
        else{
            rgb=mix(vec3(fin.rgb),vec3(fc),clamp(f,0.0,1.0))/255.0;
            if(quality==2u&&f>0.0&&f<1.0){
                const float bayer[16]=float[16](0.0,8.0,2.0,10.0,12.0,4.0,14.0,6.0,3.0,11.0,1.0,9.0,15.0,7.0,13.0,5.0);
                ivec2 p=ivec2(gl_FragCoord.xy)&3;
                rgb=clamp(rgb+vec3((bayer[p.y*4+p.x]-7.5)/(16.0*255.0)),0.0,1.0);
            }
        }
    }
    o_blend=vec4(rgb,float(fin.a)/255.0);
    o_col=o_blend;
    o_col.a = float(u_alpha.z) / 255.0;
}
