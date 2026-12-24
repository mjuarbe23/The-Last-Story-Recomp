import ctypes as C, os
os.environ['EGL_PLATFORM']='surfaceless';os.environ['LIBGL_ALWAYS_SOFTWARE']='1'
E=C.CDLL('libEGL.so.1');G=C.CDLL('libGL.so.1')
def fn(lib,n,ret,*args):
 f=getattr(lib,n);f.restype=ret;f.argtypes=args;return f
I=C.c_int;U=C.c_uint;P=C.c_void_p;F=C.c_float
D=fn(E,'eglGetDisplay',P,P)(None);print('display',D)
a=I();b=I();assert fn(E,'eglInitialize',U,P,P,P)(D,C.byref(a),C.byref(b));print(a.value,b.value)
assert fn(E,'eglBindAPI',U,U)(0x30a2)
attrs=(I*9)(0x3033,1,0x3040,8,0x3024,8,0x3023,8,0x3038);config=P();num=I();assert fn(E,'eglChooseConfig',U,P,P,P,I,P)(D,attrs,C.byref(config),1,C.byref(num));assert num.value
ctxattrs=(I*7)(0x3098,4,0x30fb,5,0x30fd,1,0x3038);ctx=fn(E,'eglCreateContext',P,P,P,P,P)(D,config,None,ctxattrs);print('ctx',ctx);assert ctx
assert fn(E,'eglMakeCurrent',U,P,P,P,P)(D,None,None,ctx)
print(fn(G,'glGetString',C.c_char_p,U)(0x1F02),fn(G,'glGetString',C.c_char_p,U)(0x1F01))
# Linux host-only shader execution via GL; only adapt resource declarations.
# No changes to algorithm body; not a Vulkan driver or game capture.
from pathlib import Path
import re,sys,numpy as np
root=Path(__file__).resolve().parents[1]
W,H=1280,1056; aw,ah=W//2,H//2
camA=(.946015775,0,1.56968546,0); camB=(-.000200040013,-1.00020003,1.,1.)
rect=(0.,24/528,1.,448/528)
def gl(n,ret,*args):return fn(G,'gl'+n,ret,*args)
def compile_shader(kind,src):
 sh=gl('CreateShader',U,U)(kind); ss=C.c_char_p(src.encode());gl('ShaderSource',None,U,I,P,P)(sh,1,C.byref(ss),None);gl('CompileShader',None,U)(sh);status=I();gl('GetShaderiv',None,U,U,P)(sh,0x8B81,C.byref(status));log=C.create_string_buffer(16384);gl('GetShaderInfoLog',None,U,I,P,P)(sh,len(log),None,log);assert status.value,log.value.decode();return sh
vertex=compile_shader(0x8B31,'#version 450 core\nvoid main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(p*2.0-1.0,0,1);}')
def program(path):
 s=path.read_text().replace('layout(set=0,binding=','layout(binding=')
 s=re.sub(r'layout\(push_constant\) uniform SsaoParams \{(.*?)\};',lambda m: ''.join('uniform '+re.sub(r'layout\(offset=\d+\)\s*','',v.strip())+';\n' for v in m.group(1).split(';') if v.strip()),s,flags=re.S)
 fs=compile_shader(0x8B30,s);p=gl('CreateProgram',U)();attach=gl('AttachShader',None,U,U);attach(p,vertex);attach(p,fs);gl('LinkProgram',None,U)(p);status=I();gl('GetProgramiv',None,U,U,P)(p,0x8B82,C.byref(status));log=C.create_string_buffer(16384);gl('GetProgramInfoLog',None,U,I,P,P)(p,len(log),None,log);assert status.value,log.value.decode();return p
def gen(name):
 x=U();gl(name,None,I,P)(1,C.byref(x));return x.value
vao=gen('GenVertexArrays');gl('BindVertexArray',None,U)(vao)
def tex(w,h,data=None,fmt=0x822E):
 t=gen('GenTextures');gl('BindTexture',None,U,U)(0x0DE1,t)
 for key,val in [(0x2800,0x2600),(0x2801,0x2600),(0x2802,0x812F),(0x2803,0x812F)]:gl('TexParameteri',None,U,U,I)(0x0DE1,key,val)
 gl('TexImage2D',None,U,I,I,I,I,I,U,U,P)(0x0DE1,0,fmt,w,h,0,0x1903,0x1406,None if data is None else data.ctypes.data);return t
fbo=gen('GenFramebuffers');gl('BindFramebuffer',None,U,U)(0x8D40,fbo)
programs=[program(root/'shaders'/f'scene_ssao_{n}.frag') for n in ['ao','filter','blend']]
def draw(p,w,h,d,a,out,mode=2):
 gl('UseProgram',None,U)(p)
 for name,values in [('cameraA',camA),('cameraB',camB),('cameraDepth',camB),('signFlip',(1.,-1.)),('invSize',(1/w,1/h)),('cameraViewport',rect)]:
  loc=gl('GetUniformLocation',I,U,C.c_char_p)(p,name.encode());
  if loc>=0:gl('Uniform'+str(len(values))+'f',None,I,*([F]*len(values)))(loc,*values)
 loc=gl('GetUniformLocation',I,U,C.c_char_p)(p,b'renderMode');
 if loc>=0:gl('Uniform1i',None,I,I)(loc,mode)
 for unit,t in enumerate((d,a)):
  gl('ActiveTexture',None,U)(0x84C0+unit);gl('BindTexture',None,U,U)(0x0DE1,t)
 gl('FramebufferTexture2D',None,U,U,U,U,I)(0x8D40,0x8CE0,0x0DE1,out,0);assert gl('CheckFramebufferStatus',U,U)(0x8D40)==0x8CD5
 gl('Viewport',None,I,I,I,I)(0,0,w,h);gl('DrawArrays',None,U,I,I)(4,0,3)
 values=np.empty((h,w),np.float32);gl('ReadPixels',None,I,I,I,I,U,U,P)(0,0,w,h,0x1903,0x1406,values.ctypes.data);assert gl('GetError',U)()==0;return values

def scene(z,delta):
 # Contact step at image center; geometry depth outside viewport deliberately
 # valid to ensure viewport clipping doesn't pick it up.
 eye=np.full((H,W),-z,np.float32);eye[H//3:2*H//3,W//2:W//2+W//8]=-z+delta
 depth=(camB[3]-camB[2]*camB[0]-camB[2]*camB[1]/eye).astype(np.float32)
 return depth

def run(z,delta,ps):
 d=tex(W,H,scene(z,delta));raw=tex(aw,ah,fmt=0x822D);fil=tex(aw,ah,fmt=0x822D);out=tex(W,H)
 a=draw(ps[0],aw,ah,d,d,raw);b=draw(ps[1],aw,ah,d,raw,fil);c=draw(ps[2],W,H,d,fil,out)
 debug=draw(ps[2],W,H,d,fil,out,4);assert np.max(np.abs(c-(.7+.3*debug)))<2e-6
 return a,b,c
oldroot=Path(sys.argv[1]) if len(sys.argv)>1 else None
oldps=[program(oldroot/'shaders'/f'scene_ssao_{n}.frag') for n in ['ao','filter','blend']] if oldroot else None
for z in [5.,15.,30.,60.,100.]:
 a,b,c=run(z,0,programs);assert np.min(c)>.99999,(z,np.min(c))
 a,b,c=run(z,z*.018,programs)
 # Receiver strip about 15 reference pixels before the step; same camera geometry.
 region=c[H//2-40:H//2+40,W//2-10:W//2]
 mean=float(np.mean(1-region)); assert mean>.025,(z,mean);assert np.min(c)>=.69999
 assert np.all(c[:int(rect[1]*H)-1,:]>.99999) and np.all(c[int((rect[1]+rect[3])*H)+1:,:]>.99999)
 a,b,f=run(z,z*.5,programs);assert np.min(f)>.9999,(z,np.min(f))
 old=float('nan')
 if oldps:
  _,_,o=run(z,z*.018,oldps);old=float(np.mean(1-o[H//2-40:H//2+40,W//2-10:W//2]))
 print(f'z={z:5g}: receiver mean darkening old={old:.5f} new={mean:.5f}; flat/distant neutral, diagnostic exact, viewport excluded')
print('PASS: real software GL shader execution (Vulkan GLSL math with GL resource declarations), raw + filter + composite multiplier across five distances')
