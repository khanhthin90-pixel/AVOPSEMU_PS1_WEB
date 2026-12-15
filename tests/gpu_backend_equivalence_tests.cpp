// GPU-only rendering, verified without a GPU: the shader core (src/gpu_raster_core.hpp, the same text the Direct3D 11 backend
// compiles as HLSL) is run here as C++ behind a model backend, and the VRAM it produces is compared pixel by pixel with the
// CPU rasterizer after feeding both the very same GP0 words.
#include "gpu.hpp"
#include "display.hpp"
#include "hlsl_shim.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
using Prim=ps1::GpuPrim;
namespace {
RWTexture2D<uint> vram;
Texture2D<uint> source;
#define AVOPS_SHADER_AS_CPP
#include "gpu_raster_core.hpp"
static_assert(F_TEXTURED==ps1::gpu_prim::textured&&F_RAW==ps1::gpu_prim::raw&&F_SEMI==ps1::gpu_prim::semi&&F_DITHER==ps1::gpu_prim::dither,"flag mirror");
static_assert(F_CHECK==ps1::gpu_prim::check_mask&&F_FORCE==ps1::gpu_prim::force_mask&&F_FLAT==ps1::gpu_prim::flat,"flag mirror");
static_assert(K_TRI==ps1::gpu_prim::kind_triangle&&K_RECT==ps1::gpu_prim::kind_rect&&K_FILL==ps1::gpu_prim::kind_fill&&K_COPY==ps1::gpu_prim::kind_copy,"kind mirror");
}
extern const char* shader_core_text();
extern std::size_t shader_core_size();
namespace {
void ck(bool ok,const std::string& what){if(!ok)throw std::runtime_error(what);}
// Executes backend calls with the shared shader core, in the same decomposition the D3D11 backend uses.
struct Model:ps1::GpuBackend{
 std::vector<uint> mem=std::vector<uint>(1024*512,0),stage=std::vector<uint>(1024*512,0),snapshot=std::vector<uint>(1024*512,0);
 uint draws=0,lines=0,copies=0,uploads=0,fills=0,reads=0;
 void run(const Prim& p,const std::vector<uint>* src){
  vram.data=&mem;source.data=src;
  for(int y=p.y0;y<=p.y1;y++)for(int x=p.x0;x<=p.x1;x++)shade_prim(p,x,y);
 }
 void draw(const Prim& p)override{draws++;run(p,&stage);}
 void draw_line(const Prim& p,unsigned points)override{
  lines++;vram.data=&mem;source.data=&stage;
  for(unsigned i=0;i<points;i++){const LinePoint lp=line_point(p,int(i));if(lp.valid)shade_fragment(p,lp.x,lp.y,lp.color,0);}
 }
 void segments(unsigned x,unsigned y,unsigned w,unsigned h,Prim base,const std::vector<uint>* src){
  ps1::for_wrapped_rects(x,y,w,h,[&](unsigned sx,unsigned sy,unsigned sw,unsigned sh){
   Prim p=base;p.x0=int(sx);p.y0=int(sy);p.x1=int(sx+sw-1);p.y1=int(sy+sh-1);run(p,src);});
 }
 void fill(unsigned x,unsigned y,unsigned w,unsigned h,uint16_t value)override{
  fills++;Prim p;p.ca=value;p.flags=int(ps1::gpu_prim::kind_fill<<ps1::gpu_prim::kind_shift);segments(x,y,w,h,p,&stage);
 }
 void upload(unsigned x,unsigned y,unsigned w,unsigned h,const uint16_t* pixels,bool check,bool force)override{
  uploads++;
  for(unsigned r=0;r<h;r++)for(unsigned c=0;c<w;c++)stage[r*1024+c]=pixels[r*w+c];
  Prim p;p.ax=int(x);p.ay=int(y);
  p.flags=int((ps1::gpu_prim::kind_copy<<ps1::gpu_prim::kind_shift)|(check?ps1::gpu_prim::check_mask:0u)|(force?ps1::gpu_prim::force_mask:0u));
  segments(x,y,w,h,p,&stage);
 }
 void copy(unsigned sx,unsigned sy,unsigned dx,unsigned dy,unsigned w,unsigned h,bool check,bool force)override{
  copies++;snapshot=mem;
  Prim p;p.ax=int(dx);p.ay=int(dy);p.bx=int(sx);p.by=int(sy);
  p.flags=int((ps1::gpu_prim::kind_copy<<ps1::gpu_prim::kind_shift)|(check?ps1::gpu_prim::check_mask:0u)|(force?ps1::gpu_prim::force_mask:0u));
  segments(dx,dy,w,h,p,&snapshot);
 }
 void read(unsigned x,unsigned y,unsigned w,unsigned h,uint16_t* out)override{
  reads++;for(unsigned r=0;r<h;r++)for(unsigned c=0;c<w;c++)out[r*w+c]=uint16_t(mem[((y+r)&511)*1024+((x+c)&1023)]);
 }
 void flush()override{}
};
struct Rig{
 ps1::Gpu cpu,gpu;Model model;std::mt19937 rng;
 explicit Rig(unsigned seed):rng(seed){gpu.backend=&model;}
 uint32_t r(uint32_t n){return uint32_t(rng()%n);}
 void send(uint32_t word){cpu.gp0(word);gpu.gp0(word);}
 void background(){
  for(unsigned i=0;i<1024*512;i++){const uint16_t v=uint16_t(rng());cpu.vram[i]=v;model.mem[i]=v;}
  gpu.vram_stale=true;
 }
 static uint32_t xy(int x,int y){return (uint32_t(x)&0x7ff)|((uint32_t(y)&0x7ff)<<16);}
 uint32_t color(){return r(0x1000000);}
 void state(){
  switch(r(8)){
  case 0:case 1:send(0xe1000000|(rng()&0x3fff));break;
  case 2:send(0xe2000000|(rng()&0xfffff));break;
  case 3:{const unsigned l=r(40),t=r(40);send(0xe3000000|l|(t<<10));send(0xe4000000|(60+r(180))|((60+r(120))<<10));break;}
  case 4:send(0xe5000000|(uint32_t(int(r(17))-8)&2047)|((uint32_t(int(r(17))-8)&2047)<<11));break;
  case 5:case 6:send(0xe6000000|r(4));break;
  default:cpu.gp1(0x09000000|r(2));gpu.gp1(cpu.allow_texture_y512?0x09000001:0x09000000);break;
  }
 }
 void polygon(){
  const unsigned op=0x20|r(32);const bool quad=op&8,tex=op&4,gour=op&16;const unsigned n=quad?4:3;
  const bool big=r(6)==0;
  send((op<<24)|color());
  for(unsigned i=0;i<n;i++){
   if(i&&gour)send(color());
   const int range=big?400:120;
   send(xy(int(r(range))-30,int(r(big?300:100))-20));
   if(tex)send(r(256)|(r(256)<<8)|((i<2?r(65536):0)<<16));
  }
 }
 void rectangle(){
  const unsigned op=0x60|r(32);const bool tex=op&4;const unsigned size=(op>>3)&3;
  send((op<<24)|color());send(xy(int(r(200))-30,int(r(120))-20));
  if(tex)send(r(256)|(r(256)<<8)|(r(65536)<<16));
  if(!size)send((1+r(r(5)==0?300:50))|((1+r(60))<<16));
 }
 void line(){
  const unsigned op=0x40|r(32);const bool shaded=op&16,poly=op&8;
  send((op<<24)|color());send(xy(int(r(200))-30,int(r(120))-20));
  if(shaded)send(color());
  send(xy(int(r(200))-30,int(r(120))-20));
  if(poly){
   const unsigned extra=r(4);
   for(unsigned i=0;i<extra;i++){if(shaded)send(color()&0xffffff);send(xy(int(r(200))-30,int(r(120))-20));}
   send(0x55555555);
  }
 }
 void fill(){
  send(0x02000000|color());send(r(1024)|(r(512)<<16));
  send((r(5)==0?r(1024):r(100))|((r(5)==0?r(512):r(60))<<16));
 }
 void upload(){
  const unsigned x=r(1024),y=r(512),w=1+r(r(6)==0?1024:60),h=1+r(r(6)==0?512:40);
  send(0xa0000000);send(x|(y<<16));send((w&1023)|((h&511)<<16));
  const unsigned rw=(((w&1023)-1)&1023)+1,rh=((((h&511))-1)&511)+1;
  for(unsigned i=0;i<(rw*rh+1)/2;i++)send(rng());
 }
 void copy(){ // source x < 400 (or wrapping from the right edge), destination x in 450..950: never overlapping
  const unsigned w=1+r(100),h=1+r(70);const unsigned sx=r(2)?r(300):980+r(44),sy=r(512),dx=450+r(400),dy=r(512);
  send(0x80000000);send(sx|(sy<<16));send(dx|(dy<<16));send(w|(h<<16));
 }
 void read_back(){
  const unsigned x=r(1024),y=r(512),w=1+r(80),h=1+r(40);
  send(0xc0000000);send(x|(y<<16));send(w|(h<<16));
  for(unsigned i=0;i<(w*h+1)/2;i++){
   const uint32_t a=cpu.read_gp0(),b=gpu.read_gp0();
   ck(a==b,"GP0(C0h) read differs at word "+std::to_string(i));
  }
 }
};
void check_same(Rig& rig,const std::string& when){
 rig.gpu.sync_vram();
 for(unsigned i=0;i<1024*512;i++)if(rig.cpu.vram[i]!=rig.gpu.vram[i])
  throw std::runtime_error("VRAM differs "+when+" at ("+std::to_string(i%1024)+","+std::to_string(i/1024)+"): cpu "+std::to_string(rig.cpu.vram[i])+" gpu "+std::to_string(rig.gpu.vram[i]));
}
}
int main(){try{
 ck(shader_core_size()<15000,"shader core text must stay below the 16380 character MSVC string literal limit");
 const std::string text(shader_core_text(),shader_core_size());
 ck(text.find('#')==std::string::npos,"shader text must not contain preprocessor characters");
 ck(std::count(text.begin(),text.end(),'{')==std::count(text.begin(),text.end(),'}'),"unbalanced braces in shader text");
 unsigned commands=0;
 for(unsigned test=0;test<400;test++){
  Rig rig(0x6a7500+test);rig.background();
  // Draw area / state so most primitives land in a small visible box on top of a random background.
  rig.send(0xe3000000);rig.send(0xe4000000|255|(199<<10));rig.send(0xe5000000);rig.send(0xe6000000|(test&3));
  for(unsigned step=0;step<60;step++){
   switch(rig.r(16)){
   case 0:case 1:case 2:rig.state();break;
   case 3:case 4:case 5:case 6:case 7:case 8:rig.polygon();break;
   case 9:case 10:rig.rectangle();break;
   case 11:rig.line();break;
   case 12:rig.fill();break;
   case 13:rig.upload();break;
   case 14:rig.copy();break;
   default:rig.read_back();break;
   }
   commands++;
   if(step%20==19)check_same(rig,"after test "+std::to_string(test)+" step "+std::to_string(step));
  }
  check_same(rig,"at the end of test "+std::to_string(test));
  // Display scan-out against ps1::display_pixel().
  for(unsigned v=0;v<4;v++){
   ps1::DisplayView view;view.x=rig.r(1024);view.y=rig.r(512);view.width=4+rig.r(120);view.height=1+rig.r(60);view.rgb24=rig.r(2);view.disabled=rig.r(8)==0;
   vram.data=&rig.model.mem;
   for(unsigned y=0;y<view.height;y++)for(unsigned x=0;x<view.width;x++)
    ck(resolve_pixel(int(view.x),int(view.y),view.rgb24,view.disabled,int(x),int(y))==ps1::display_pixel(rig.cpu,view,x,y),"display resolve differs");
  }
 }
 // The partial-upload rule: GP1(01h) in the middle of a transfer keeps the pixels already received, like the CPU path.
 {Rig rig(77);rig.background();
  rig.send(0xa0000000);rig.send(10|(20<<16));rig.send(5|(4<<16));for(unsigned i=0;i<7;i++)rig.send(0x9e3779b9u*(i+1));
  rig.cpu.gp1(0x01000000);rig.gpu.gp1(0x01000000);check_same(rig,"after GP1(01h) mid-upload");}
 std::cout<<"gpu backend equivalence ok ("<<commands<<" random commands, shader text "<<shader_core_size()<<" chars)\n";
 return 0;
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<"\n";return 1;}}
