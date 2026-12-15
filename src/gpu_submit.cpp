#include "gpu.hpp"
#include <algorithm>
// Encoders that turn decoded GP0 primitives into GpuPrim records for a GpuBackend (GPU-only rendering).
// Every decision the CPU rasterizer makes before touching a pixel (extent check, winding swap, clip box, blank texture page,
// dither rule) is still made in gpu_render.cpp / gpu_lines.cpp; only the per-pixel work moves to the GPU.
namespace ps1 {
namespace {
uint32_t flags_for(unsigned kind,bool textured,bool raw,bool semi,bool dither,bool flat,bool check_mask,bool force_mask,uint32_t draw_mode){
 using namespace gpu_prim;
 return (textured?gpu_prim::textured:0u)|(raw?gpu_prim::raw:0u)|(semi?gpu_prim::semi:0u)|(dither?gpu_prim::dither:0u)|(flat?gpu_prim::flat:0u)
  |(check_mask?gpu_prim::check_mask:0u)|(force_mask?gpu_prim::force_mask:0u)|(((draw_mode>>5)&3)<<blend_shift)|(kind<<kind_shift);
}
}
void Gpu::sync_vram()const{
 if(!backend||!vram_stale)return;
 backend->read(0,0,1024,512,vram.data());
 vram_stale=false;
}
void Gpu::flush_partial_upload(){
 if(!backend||!upload_w||!upload_index)return;
 const unsigned full_rows=upload_index/upload_w,rest=upload_index%upload_w;
 if(full_rows)backend->upload(upload_x,upload_y,upload_w,full_rows,upload_buffer.data(),check_mask,force_mask);
 if(rest)backend->upload(upload_x,(upload_y+full_rows)&511,rest,1,upload_buffer.data()+size_t(full_rows)*upload_w,check_mask,force_mask);
 vram_stale=true;
}
void Gpu::fill_texture_fields(GpuPrim& p,uint16_t clut)const{
 const unsigned mx=(texture_window&31)*8,my=((texture_window>>5)&31)*8;
 p.base_x=int((draw_mode&15)*64);p.base_y=int(((draw_mode>>4)&1)*256);p.depth=int((draw_mode>>7)&3);
 p.mx=int(mx);p.my=int(my);p.wx=int((((texture_window>>10)&31)*8)&mx);p.wy=int((((texture_window>>15)&31)*8)&my);
 p.pal_x=int((clut&63)*16);p.pal_y=int((clut>>6)&511);
}
void Gpu::submit_triangle(const Vertex& a,const Vertex& b,const Vertex& c,int64_t area,int x0,int x1,int y0,int y1,uint16_t clut,bool textured,bool raw,bool semi,bool dither){
 if(x0>x1||y0>y1)return;
 if(textured&&texture_blank())return; // the CPU path samples 0 everywhere, i.e. draws nothing
 GpuPrim p;
 p.x0=x0;p.y0=y0;p.x1=x1;p.y1=y1;
 p.ax=a.x;p.ay=a.y;p.au=a.u;p.av=a.v;p.bx=b.x;p.by=b.y;p.bu=b.u;p.bv=b.v;p.cx=c.x;p.cy=c.y;p.cu=c.u;p.cv=c.v;
 p.ca=int32_t(a.color&0xffffff);p.cb=int32_t(b.color&0xffffff);p.cc=int32_t(c.color&0xffffff);p.area=int32_t(area);
 const bool flat=p.ca==p.cb&&p.ca==p.cc;
 p.flags=int32_t(flags_for(gpu_prim::kind_triangle,textured,raw,semi,dither,flat,check_mask,force_mask,draw_mode));
 if(textured)fill_texture_fields(p,clut);
 backend->draw(p);vram_stale=true;
}
void Gpu::submit_rectangle(int x,int y,int x0,int x1,int y0,int y1,unsigned u,unsigned v,int du,int dv,uint16_t clut,uint32_t color,bool textured,bool raw,bool semi){
 if(x0>x1||y0>y1)return;
 if(textured&&texture_blank())return;
 GpuPrim p;
 p.x0=x0;p.y0=y0;p.x1=x1;p.y1=y1;
 p.ax=x;p.ay=y;p.au=int(u);p.av=int(v);p.bu=du;p.bv=dv;p.ca=int32_t(color&0xffffff);
 p.flags=int32_t(flags_for(gpu_prim::kind_rect,textured,raw,semi,false,false,check_mask,force_mask,draw_mode));
 if(textured)fill_texture_fields(p,clut);
 backend->draw(p);vram_stale=true;
}
void Gpu::submit_line(const Vertex& a,const Vertex& b,bool semi,unsigned points){
 GpuPrim p;
 p.x0=std::max(0,left);p.y0=std::max(0,top);p.x1=std::min(1023,right);p.y1=std::min(511,bottom);
 p.ax=a.x;p.ay=a.y;p.bx=b.x;p.by=b.y;p.ca=int32_t(a.color&0xffffff);p.cb=int32_t(b.color&0xffffff);
 p.flags=int32_t(flags_for(gpu_prim::kind_triangle,false,false,semi,(draw_mode&0x200)!=0,false,check_mask,force_mask,draw_mode));
 backend->draw_line(p,points);vram_stale=true;
}
}
