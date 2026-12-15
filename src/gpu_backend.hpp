#pragma once
#include <algorithm>
#include <cstdint>
namespace ps1 {
// One GPU primitive record: 32 x int32 = 128 bytes. The same field list builds the C++ struct, the HLSL struct and the
// per-instance record the Direct3D 11 backend uploads, so the three can never drift apart.
#define AVOPS_PRIM_FIELDS(X) \
 X(x0) X(y0) X(x1) X(y1) \
 X(ax) X(ay) X(au) X(av) \
 X(bx) X(by) X(bu) X(bv) \
 X(cx) X(cy) X(cu) X(cv) \
 X(ca) X(cb) X(cc) X(area) \
 X(flags) X(base_x) X(base_y) X(depth) \
 X(mx) X(my) X(wx) X(wy) \
 X(pal_x) X(pal_y) X(pad0) X(pad1)
struct GpuPrim {
#define AVOPS_PRIM_X(name) int32_t name=0;
 AVOPS_PRIM_FIELDS(AVOPS_PRIM_X)
#undef AVOPS_PRIM_X
};
static_assert(sizeof(GpuPrim)==128,"GpuPrim must stay 128 bytes (D3D11 structured buffer stride)");
// Meaning of GpuPrim::flags. Mirrored by the F_* / K_* constants in gpu_raster_core.hpp (checked by the tests).
namespace gpu_prim {
constexpr uint32_t textured=1,raw=2,semi=4,dither=8,check_mask=16,force_mask=32,flat=64;
constexpr uint32_t kind_triangle=0,kind_rect=1,kind_fill=2,kind_copy=3,kind_shift=12,blend_shift=8;
}
// A VRAM that lives on the GPU. When Gpu::backend is set the Gpu object only decodes the GP0 stream; every pixel write,
// texture fetch, blend and mask test happens on the backend, and Gpu::vram is only a lazily refreshed readback copy.
struct GpuBackend {
 virtual ~GpuBackend()=default;
 // Triangle / rectangle: the pixels of [x0..x1]x[y0..y1] are shaded one by one by the GPU.
 virtual void draw(const GpuPrim& prim)=0;
 // Line: `points` consecutive steps starting at prim.a. The clip rectangle is x0..y1.
 virtual void draw_line(const GpuPrim& prim,unsigned points)=0;
 // GP0(02h): raw write, wraps around the VRAM edges, no clipping, no mask logic.
 virtual void fill(unsigned x,unsigned y,unsigned w,unsigned h,uint16_t value)=0;
 // GP0(A0h): pixels are row-major, w*h of them; coordinates wrap.
 virtual void upload(unsigned x,unsigned y,unsigned w,unsigned h,const uint16_t* pixels,bool check_mask,bool force_mask)=0;
 // GP0(80h): VRAM to VRAM, as if the source rectangle was copied out first.
 virtual void copy(unsigned sx,unsigned sy,unsigned dx,unsigned dy,unsigned w,unsigned h,bool check_mask,bool force_mask)=0;
 // GP0(C0h) and debugging: w*h pixels, row-major, wrapping. Waits for the GPU.
 virtual void read(unsigned x,unsigned y,unsigned w,unsigned h,uint16_t* out)=0;
 // Called at VBlank: submit queued work to the GPU.
 virtual void flush()=0;
};
// Calls f(x,y,w,h) for every non-wrapping piece (at most four) of a rectangle that wraps at 1024x512. Needs x<1024, y<512.
template<class F> void for_wrapped_rects(unsigned x,unsigned y,unsigned w,unsigned h,F&& f){
 if(!w||!h)return;
 const unsigned w1=std::min(w,1024u-x),w2=w-w1,h1=std::min(h,512u-y),h2=h-h1;
 f(x,y,w1,h1);
 if(w2)f(0u,y,w2,h1);
 if(h2){f(x,0u,w1,h2);if(w2)f(0u,0u,w2,h2);}
}
}
