#version 450 core
layout(set=0,binding=0) uniform sampler2D u_input;
layout(push_constant) uniform UtilityParams { ivec2 u_inputSize; ivec2 u_outputSize; };
layout(location=0) out vec4 o;
vec3 px(ivec2 p) { return texelFetch(u_input, clamp(p,ivec2(0),u_inputSize-1),0).rgb; }
float lum(vec3 v) { return v.g+0.5*(v.r+v.b); }
void direction(inout vec2 dir, inout float len, vec2 frac, float weight,
               float a,float b,float c,float d,float e) {
    float dc=d-c, cb=c-b;
    float dx=d-b;
    float x=clamp(abs(dx)/max(max(abs(dc),abs(cb)),1e-6),0.0,1.0);
    dir.x+=dx*weight; len+=x*x*weight;
    float ec=e-c, ca=c-a;
    float dy=e-a;
    float y=clamp(abs(dy)/max(max(abs(ec),abs(ca)),1e-6),0.0,1.0);
    dir.y+=dy*weight; len+=y*y*weight;
}
void tap(inout vec3 acc,inout float wSum,vec2 offset,vec2 dir,vec2 axes,float lob,float clip,vec3 col) {
    vec2 rotated=vec2(dot(offset,dir),dot(offset,vec2(-dir.y,dir.x)))*axes;
    float d2=min(dot(rotated,rotated),clip);
    float wb=0.4*d2-1.0, wa=lob*d2-1.0;
    float w=(1.5625*wb*wb-0.5625)*wa*wa;
    acc+=col*w; wSum+=w;
}
void main() {
    ivec2 ip=ivec2(gl_FragCoord.xy);
    vec2 pos=(vec2(ip)+0.5)*vec2(u_inputSize)/vec2(u_outputSize)-0.5;
    ivec2 base=ivec2(floor(pos));
    vec2 frac=fract(pos);
    vec3 b=px(base+ivec2( 0,-1)), c=px(base+ivec2(1,-1));
    vec3 e=px(base+ivec2(-1, 0)), f=px(base), g=px(base+ivec2(1,0)), h=px(base+ivec2(2,0));
    vec3 i=px(base+ivec2(-1, 1)), j=px(base+ivec2(0,1)), k=px(base+ivec2(1,1)), l=px(base+ivec2(2,1));
    vec3 n=px(base+ivec2( 0, 2)), o2=px(base+ivec2(1,2));
    float bL=lum(b),cL=lum(c),eL=lum(e),fL=lum(f),gL=lum(g),hL=lum(h);
    float iL=lum(i),jL=lum(j),kL=lum(k),lL=lum(l),nL=lum(n),oL=lum(o2);
    vec2 dir=vec2(0);float edgeLen=0.0;
    direction(dir,edgeLen,frac,(1.-frac.x)*(1.-frac.y),bL,eL,fL,gL,jL);
    direction(dir,edgeLen,frac,frac.x*(1.-frac.y),cL,fL,gL,hL,kL);
    direction(dir,edgeLen,frac,(1.-frac.x)*frac.y,fL,iL,jL,kL,nL);
    direction(dir,edgeLen,frac,frac.x*frac.y,gL,jL,kL,lL,oL);
    float d2=dot(dir,dir);
    if(d2<1.0/32768.0)dir=vec2(1.,0.);else dir*=inversesqrt(d2);
    edgeLen=pow(edgeLen*0.5,2.0);
    float stretch=dot(dir,dir)/max(max(abs(dir.x),abs(dir.y)),1e-6);
    vec2 axes=vec2(mix(1.,stretch,edgeLen),mix(1.,0.5,edgeLen));
    float lob=mix(0.5,0.21,edgeLen);
    float clip=1.0/lob;
    vec3 mn=min(min(f,g),min(j,k));vec3 mx=max(max(f,g),max(j,k));
    vec3 sum=vec3(0.);float ws=0.;
    tap(sum,ws,vec2( 0,-1)-frac,dir,axes,lob,clip,b);
    tap(sum,ws,vec2( 1,-1)-frac,dir,axes,lob,clip,c);
    tap(sum,ws,vec2(-1, 1)-frac,dir,axes,lob,clip,i);
    tap(sum,ws,vec2( 0, 1)-frac,dir,axes,lob,clip,j);
    tap(sum,ws,vec2( 0, 0)-frac,dir,axes,lob,clip,f);
    tap(sum,ws,vec2(-1, 0)-frac,dir,axes,lob,clip,e);
    tap(sum,ws,vec2( 1, 1)-frac,dir,axes,lob,clip,k);
    tap(sum,ws,vec2( 2, 1)-frac,dir,axes,lob,clip,l);
    tap(sum,ws,vec2( 2, 0)-frac,dir,axes,lob,clip,h);
    tap(sum,ws,vec2( 1, 0)-frac,dir,axes,lob,clip,g);
    tap(sum,ws,vec2( 1, 2)-frac,dir,axes,lob,clip,o2);
    tap(sum,ws,vec2( 0, 2)-frac,dir,axes,lob,clip,n);
    o=vec4(clamp(sum/max(ws,1e-6),mn,mx),1.0);
}
