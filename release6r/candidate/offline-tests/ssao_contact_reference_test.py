#!/usr/bin/env python3
"""Historical CPU reference for contact-v1 (before viewport-v2); not the current shader or GPU execution."""
from pathlib import Path
import math, sys
root=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(root))
import compile_spirv
compile_spirv.verify_ssao_sources()
W,H=1920,1080
A,B=.946015775,1.56968546

def clamp(v,lo,hi): return min(hi,max(lo,v))
def smoothstep(a,b,x):
    t=clamp((x-a)/(b-a),0,1);return t*t*(3-2*t)
def pos(x,y,scene):
    x=clamp(math.floor(x)+.5,.5,W-.5);y=clamp(math.floor(y)+.5,.5,H-.5)
    z=scene(x,y)
    return (-z*(x/W*2-1)/A,-z*(y/H*2-1)/B,z)
def rotation(x,y):
    h=((int(x/2)*0x9E3779B9)^(int(y/2)*0x85EBCA77))&0xffffffff
    h^=h>>16;h=(h*0x7FEB352D)&0xffffffff;h^=h>>15;h=(h*0x846CA68B)&0xffffffff;h^=h>>16
    return ((h&0xffffff)+.5)*2*math.pi/16777216

def ao(x,y,scene,new):
    P=pos(x,y,scene);occ=0
    # Receiver is a front-facing plane, N=(0,0,1), to isolate sampling.
    for k in range(32):
        t=(k+.5)/32;angle=k*2.39996323+rotation(x,y)
        rad=3+(29*t if new else 21*math.sqrt(t))
        Q=pos(x+math.cos(angle)*rad,y+math.sin(angle)*rad,scene)
        delta=tuple(q-p for q,p in zip(Q,P));dist=math.sqrt(sum(d*d for d in delta))
        if not .02<=dist<=.9:continue
        hemi=max(delta[2]/dist-(.10 if new else .16),0)
        occ+=hemi*(1-smoothstep(.10,.9,dist))
    return 1-clamp(occ/32*(2.5 if new else 1.45),0,.30 if new else .16)

flat=lambda x,y:-5.
contact=lambda x,y:-4.8 if 960<=x<1050 and 480<=y<600 else -5.
far=lambda x,y:-2.0 if 960<=x<1050 and 480<=y<600 else -5.
points=[(x+.5,y+.5) for x in range(930,960,2) for y in range(500,580,2)]
for x,y in points:
    assert ao(x,y,flat,True)==1 and ao(x,y,far,True)==1
    assert .7<=ao(x,y,contact,True)<=1
old=sum(1-ao(x,y,contact,False) for x,y in points)/len(points)
new=sum(1-ao(x,y,contact,True) for x,y in points)/len(points)
assert new>old>0
# Normalized depth-guided weighting, as in the final GLSL.
def factor(taps,z0):
    sigma=max(.04,abs(z0)*.014)
    weights=[w*math.exp(-abs(z-z0)/sigma) for a,z,w in taps]
    total=sum(weights)
    return clamp(sum(t[0]*w for t,w in zip(taps,weights))/total if total>1e-5 else 1,.7,1)
assert factor([(1,-5,.25)]*4,-5)==1
assert math.isclose(factor([(.7,-5,.25)]*4,-5),.7)
assert factor([(1,-5,.25),(.7,-2,.75)],-5)>.99999
for i in range(301):
    f=.7+i*.001;debug=clamp((f-.7)/.3,0,1)
    assert math.isclose(.7+.3*debug,f,abs_tol=1e-8)
    rgba=(.2,.5,.8,.6);out=tuple(c*f for c in rgba[:3])+(rgba[3],)
    assert out[3]==rgba[3] and all(0<=a<=b for a,b in zip(out,rgba))
print(f'PASS: {len(points)} synthetic receiver samples; mean contact darkening {old:.6f} -> {new:.6f}; flat/distant silhouette remain neutral')
print('PASS: final factor bounds, depth-edge rejection, diagnostic encoding, RGB multiply/alpha preservation (CPU reference only)')
