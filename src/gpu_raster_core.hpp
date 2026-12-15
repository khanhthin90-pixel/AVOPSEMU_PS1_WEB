// Pixel-exact PS1 rasterizer core, written once and compiled twice:
//  * as HLSL (d3d11_gpu_backend.cpp stringizes it into the Direct3D 11 shaders), and
//  * as plain C++ (tests/gpu_backend_equivalence_tests.cpp defines AVOPS_SHADER_AS_CPP and a tiny HLSL shim), where the very
//    same text is run against the CPU rasterizer in gpu_render.cpp and compared pixel by pixel.
// Rules for editing: no preprocessor directives or macros inside the blocks, no HLSL keywords as names (sample, texture, line,
// point, triangle, dst, step ...), no references/initializer lists, no division by a value that can be zero.
// Integer ranges: triangle extents are < 1024x512, so every edge value and every weighted sum fits in int32.
//
// The code expects, before it: `struct Prim`, `RWTexture2D<uint> vram` (the 1024x512 VRAM, one pixel per uint, low 16 bits)
// and `Texture2D<uint> source` (upload staging or VRAM snapshot, used by K_COPY).
#ifdef AVOPS_SHADER_AS_CPP
#define AVOPS_SHADER(...) __VA_ARGS__
#else
#define AVOPS_SHADER(...) #__VA_ARGS__
#endif
#ifndef AVOPS_SHADER_AS_CPP
inline constexpr char gpu_raster_core_hlsl[]=
#endif
AVOPS_SHADER(
static const uint F_TEXTURED=1;
static const uint F_RAW=2;
static const uint F_SEMI=4;
static const uint F_DITHER=8;
static const uint F_CHECK=16;
static const uint F_FORCE=32;
static const uint F_FLAT=64;
static const uint K_TRI=0;
static const uint K_RECT=1;
static const uint K_FILL=2;
static const uint K_COPY=3;
static const int dither_matrix[16]={-4,0,-3,1,2,-2,3,-1,-3,1,-4,0,3,-1,2,-2};
struct LinePoint{int x;int y;uint color;int valid;};
uint vram_load(int x,int y){return vram[uint2(uint(x&1023),uint(y&511))];}
void vram_store(int x,int y,uint value){vram[uint2(uint(x&1023),uint(y&511))]=value;}
void put_pixel(uint flags,int x,int y,uint value){
 if((flags&F_CHECK)!=0){
  uint back=vram_load(x,y);
  if((back&0x8000)!=0)return;
 }
 if((flags&F_FORCE)!=0)value=value|0x8000;
 vram_store(x,y,value);
}
uint blend_pixel(uint back,uint value,uint mode){
 uint result=value&0x8000;
 for(int s=0;s<15;s+=5){
  int b=int((back>>uint(s))&31);
  int v=int((value>>uint(s))&31);
  int r;
  if(mode==0)r=(b>>1)+(v>>1);
  else if(mode==1)r=min(b+v,31);
  else if(mode==2)r=max(b-v,0);
  else r=min(b+(v>>2),31);
  result=result|(uint(r)<<uint(s));
 }
 return result;
}
// Same arithmetic as the CPU TexSampler: window, page, optional CLUT lookup. Reads VRAM live.
uint tex_sample(Prim p,int u,int v){
 u=((u&255)&~p.mx)|p.wx;
 v=((v&255)&~p.my)|p.wy;
 int shift=0;
 if(p.depth==0)shift=2;
 else if(p.depth==1)shift=1;
 uint value=vram_load(p.base_x+(u>>shift),p.base_y+v);
 if(p.depth<2){
  uint index;
  if(p.depth==0)index=(value>>uint((u&3)*4))&15;
  else index=(value>>uint((u&1)*8))&255;
  value=vram_load(p.pal_x+int(index),p.pal_y);
 }
 return value;
}
// One pixel of Gpu::fragment(): modulate, dither, semi-transparency, then the mask-bit rules of Gpu::pixel().
void shade_fragment(Prim p,int x,int y,uint color,uint texel){
 uint flags=uint(p.flags);
 bool textured=(flags&F_TEXTURED)!=0;
 if(textured&&texel==0)return;
 uint value;
 if(textured&&(flags&F_RAW)!=0)value=texel;
 else{
  int c0=int(color&255);
  int c1=int((color>>8)&255);
  int c2=int((color>>16)&255);
  if(textured){
   c0=(int(texel&31)*c0)>>4;
   c1=(int((texel>>5)&31)*c1)>>4;
   c2=(int((texel>>10)&31)*c2)>>4;
  }
  if((flags&F_DITHER)!=0){
   int adjust=dither_matrix[((y&3)<<2)|(x&3)];
   c0=clamp(c0+adjust,0,255);
   c1=clamp(c1+adjust,0,255);
   c2=clamp(c2+adjust,0,255);
  }else{
   c0=min(c0,255);
   c1=min(c1,255);
   c2=min(c2,255);
  }
  value=uint(c0>>3)|(uint(c1>>3)<<5)|(uint(c2>>3)<<10);
  if(textured)value=value|(texel&0x8000);
 }
 if((flags&F_SEMI)!=0&&(!textured||(texel&0x8000)!=0)){
  value=blend_pixel(vram_load(x,y),value,(flags>>8)&3);
 }
 put_pixel(flags,x,y,value);
}
void shade_triangle(Prim p,int x,int y){
 int w0=(p.cx-p.bx)*(y-p.by)-(p.cy-p.by)*(x-p.bx);
 int w1=(p.ax-p.cx)*(y-p.cy)-(p.ay-p.cy)*(x-p.cx);
 int w2=(p.bx-p.ax)*(y-p.ay)-(p.by-p.ay)*(x-p.ax);
 int t0=1;
 int t1=1;
 int t2=1;
 if(p.cy<p.by||(p.cy==p.by&&p.cx>p.bx))t0=0;
 if(p.ay<p.cy||(p.ay==p.cy&&p.ax>p.cx))t1=0;
 if(p.by<p.ay||(p.by==p.ay&&p.bx>p.ax))t2=0;
 if(w0<t0||w1<t1||w2<t2)return;
 uint area=uint(p.area);
 uint color=uint(p.ca);
 if((uint(p.flags)&F_FLAT)==0){
  uint r=uint(w0*(p.ca&255)+w1*(p.cb&255)+w2*(p.cc&255))/area;
  uint g=uint(w0*((p.ca>>8)&255)+w1*((p.cb>>8)&255)+w2*((p.cc>>8)&255))/area;
  uint b=uint(w0*((p.ca>>16)&255)+w1*((p.cb>>16)&255)+w2*((p.cc>>16)&255))/area;
  color=r|(g<<8)|(b<<16);
 }
 uint texel=0;
 if((uint(p.flags)&F_TEXTURED)!=0){
  int u=int(uint(w0*p.au+w1*p.bu+w2*p.cu)/area);
  int v=int(uint(w0*p.av+w1*p.bv+w2*p.cv)/area);
  texel=tex_sample(p,u,v);
 }
 shade_fragment(p,x,y,color,texel);
}
// Rectangle: a = origin (x,y) and first texel (u,v), b.u / b.v = per-pixel texel step (+1 or -1 when flipped).
void shade_rect(Prim p,int x,int y){
 uint texel=0;
 if((uint(p.flags)&F_TEXTURED)!=0)texel=tex_sample(p,p.au+(x-p.ax)*p.bu,p.av+(y-p.ay)*p.bv);
 shade_fragment(p,x,y,uint(p.ca),texel);
}
// Copy / upload: a = destination origin of the whole transfer, b = source origin inside `source`.
void shade_copy(Prim p,int x,int y){
 int sx=(p.bx+((x-p.ax)&1023))&1023;
 int sy=(p.by+((y-p.ay)&511))&511;
 uint value=source.Load(int3(sx,sy,0));
 put_pixel(uint(p.flags),x,y,value);
}
void shade_prim(Prim p,int x,int y){
 uint kind=(uint(p.flags)>>12)&15;
 if(kind==K_FILL)vram_store(x,y,uint(p.ca));
 else if(kind==K_COPY)shade_copy(p,x,y);
 else if(kind==K_RECT)shade_rect(p,x,y);
 else shade_triangle(p,x,y);
}
// Step i (0..max(dx,dy)) of the line from a to b, in closed form. Equals the CPU error-accumulation walk step for step.
LinePoint line_point(Prim p,int i){
 LinePoint r;
 int dx=abs(p.bx-p.ax);
 int dy=abs(p.by-p.ay);
 int n=max(dx,dy);
 int sx=-1;
 int sy=-1;
 if(p.ax<p.bx)sx=1;
 if(p.ay<p.by)sy=1;
 r.x=p.ax;
 r.y=p.ay;
 if(dx>=dy){
  r.x=p.ax+sx*i;
  if(dx>0)r.y=p.ay+sy*((2*dy*i+dx-1)/(2*dx));
 }else{
  r.y=p.ay+sy*i;
  r.x=p.ax+sx*((2*dx*i+dy-1)/(2*dy));
 }
 uint color=uint(p.ca);
 if(n>0){
  color=0;
  for(int s=0;s<24;s+=8){
   int c0=(p.ca>>s)&255;
   int c1=(p.cb>>s)&255;
   color=color|(uint(((n-i)*c0+i*c1)/n)<<uint(s));
  }
 }
 r.color=color;
 r.valid=0;
 if(r.x>=p.x0&&r.x<=p.x1&&r.y>=p.y0&&r.y<=p.y1)r.valid=1;
 return r;
}
// Display scan-out: one output pixel (0x00RRGGBB) of the visible area, same as ps1::display_pixel().
uint resolve_pixel(int view_x,int view_y,int rgb24,int disabled,int ox,int oy){
 if(disabled!=0)return 0;
 int row=(view_y+oy)&511;
 if(rgb24==0){
  uint c=vram_load(view_x+ox,row)&0x7fff;
  uint r=c&31;
  uint g=(c>>5)&31;
  uint b=(c>>10)&31;
  return (((r<<3)|(r>>2))<<16)|(((g<<3)|(g>>2))<<8)|((b<<3)|(b>>2));
 }
 uint rgb=0;
 for(int k=0;k<3;k++){
  int index=(view_x*2+ox*3+k)&2047;
  uint word=vram_load(index>>1,row);
  rgb=(rgb<<8)|((word>>uint((index&1)*8))&255);
 }
 return rgb;
}
)
#ifndef AVOPS_SHADER_AS_CPP
;
#endif
