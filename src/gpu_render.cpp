#include "gpu.hpp"
#include "gpu_perf_timer.hpp"
#include <algorithm>
// MSVC does not define __SSE2__: test its own x64 / SSE2 macros too, otherwise the vector path is silently compiled out.
#if defined(__SSE2__)||defined(_M_X64)||(defined(_M_IX86_FP)&&_M_IX86_FP>=2)
#define AVOPS_SSE2 1
#include <emmintrin.h>
#endif
namespace ps1 {
namespace {
int sx11(uint32_t word){const int n=word&2047;return n&1024?n-2048:n;}
int64_t edge(const Gpu::Vertex& a,const Gpu::Vertex& b,const Gpu::Vertex& p){return int64_t(b.x-a.x)*(p.y-a.y)-int64_t(b.y-a.y)*(p.x-a.x);}
bool inclusive(const Gpu::Vertex& a,const Gpu::Vertex& b){return b.y<a.y||(b.y==a.y&&b.x>a.x);}
uint16_t opaque_rgb(uint32_t color){return uint16_t(((color>>3)&31)|((color>>6)&0x3e0)|((color>>9)&0x7c00));}
// Texture-page / texture-window / CLUT constants hoisted once per primitive. sample() is the same arithmetic as
// Gpu::texel() but still reads VRAM live for every texel (framebuffer/texture feedback and palette overlap stay exact).
struct TexSampler {
 const uint16_t* vram;bool blank;unsigned mx,my,wx,wy,base_x,base_y,depth,shift,palette_row,palette_x;
 TexSampler(const Gpu& g,uint16_t clut):vram(g.vram.data()),blank((g.draw_mode&0x800)&&g.allow_texture_y512),
  mx((g.texture_window&31)*8),my(((g.texture_window>>5)&31)*8),
  wx((((g.texture_window>>10)&31)*8)&mx),wy((((g.texture_window>>15)&31)*8)&my),
  base_x((g.draw_mode&15)*64),base_y(((g.draw_mode>>4)&1)*256),depth((g.draw_mode>>7)&3),
  shift(depth==0?2u:depth==1?1u:0u),palette_row(((clut>>6)&511)*1024),palette_x((clut&63)*16){}
 uint16_t sample(unsigned u,unsigned v)const{
  if(blank)return 0;
  u=((u&255)&~mx)|wx;v=((v&255)&~my)|wy;
  uint16_t value=vram[((base_y+v)&511)*1024+((base_x+(u>>shift))&1023)];
  if(depth<2){
   const unsigned index=depth==0?(value>>((u&3)*4))&15:(value>>((u&1)*8))&255;
   value=vram[palette_row+((palette_x+index)&1023)];
  }
  return value;
 }
};
// Exact floor(n/area) for n>=0 stepped by a constant: q/r advance with adds only, so there is no per-pixel division.
struct DivStep {
 int64_t q=0,r=0,qs=0,rs=0;
 void setup(int64_t step,int64_t area){qs=step/area;rs=step%area;if(rs<0){rs+=area;qs--;}}
 void start(int64_t n,int64_t area){q=n/area;r=n%area;}
 void next(int64_t area){q+=qs;r+=rs;if(r>=area){r-=area;q++;}}
};
// Restricts k in [lo,hi] to the values where row+step*k>=threshold (the inside test, solved instead of tested per pixel).
bool clip_edge(int64_t row,int64_t step,int64_t threshold,int64_t& lo,int64_t& hi){
 if(step==0)return row>=threshold;
 if(step>0){const int64_t need=threshold-row;if(need>0)lo=std::max(lo,(need+step-1)/step);return true;}
 const int64_t room=row-threshold;if(room<0)return false;
 hi=std::min(hi,room/(-step));return true;
}
#ifndef AVOPSEMU_TEXTURED_TRIANGLE_REFERENCE
void render_textured_triangle_generic(Gpu& gpu,Gpu::Vertex a,Gpu::Vertex b,Gpu::Vertex c,int64_t area,int x0,int x1,int y0,int y1,uint16_t clut,bool flat,bool raw,bool semi,bool dither){
 if(x0>x1||y0>y1)return;
 const bool i0=inclusive(b,c),i1=inclusive(c,a),i2=inclusive(a,b);
 const int64_t t0=i0?0:1,t1=i1?0:1,t2=i2?0:1; // w==0 counts as inside only on an inclusive edge
 const Gpu::Vertex origin{x0,y0,0,0,0};
 auto row0=edge(b,c,origin),row1=edge(c,a,origin),row2=edge(a,b,origin);
 const int64_t step0_x=b.y-c.y,step1_x=c.y-a.y,step2_x=a.y-b.y;
 const int64_t step0_y=c.x-b.x,step1_y=a.x-c.x,step2_y=b.x-a.x;
 const bool flat_u=a.u==b.u&&a.u==c.u,flat_v=a.v==b.v&&a.v==c.v;
 const TexSampler tex(gpu,clut);
 DivStep us,vs,cs[3];
 if(!flat_u)us.setup(step0_x*a.u+step1_x*b.u+step2_x*c.u,area);
 if(!flat_v)vs.setup(step0_x*a.v+step1_x*b.v+step2_x*c.v,area);
 const int64_t ca[3]={a.color&255,(a.color>>8)&255,(a.color>>16)&255};
 const int64_t cb[3]={b.color&255,(b.color>>8)&255,(b.color>>16)&255};
 const int64_t cc[3]={c.color&255,(c.color>>8)&255,(c.color>>16)&255};
 if(!flat)for(unsigned ch=0;ch<3;ch++)cs[ch].setup(step0_x*ca[ch]+step1_x*cb[ch]+step2_x*cc[ch],area);
 const int64_t width=x1-x0;
 for(int y=y0;y<=y1;y++,row0+=step0_y,row1+=step1_y,row2+=step2_y){
  int64_t lo=0,hi=width;
  if(!clip_edge(row0,step0_x,t0,lo,hi)||!clip_edge(row1,step1_x,t1,lo,hi)||!clip_edge(row2,step2_x,t2,lo,hi)||lo>hi)continue;
  const int64_t w0=row0+step0_x*lo,w1=row1+step1_x*lo,w2=row2+step2_x*lo;
  if(!flat_u)us.start(w0*a.u+w1*b.u+w2*c.u,area);
  if(!flat_v)vs.start(w0*a.v+w1*b.v+w2*c.v,area);
  if(!flat)for(unsigned ch=0;ch<3;ch++)cs[ch].start(w0*ca[ch]+w1*cb[ch]+w2*cc[ch],area);
  const int first=x0+int(lo),last=x0+int(hi);
  for(int x=first;x<=last;x++){
   const unsigned u=flat_u?unsigned(a.u):unsigned(us.q);
   const unsigned v=flat_v?unsigned(a.v):unsigned(vs.q);
   const uint16_t sample=tex.sample(u,v);
   if(raw&&!semi){if(sample)gpu.pixel(unsigned(y*1024+x),sample);}
   else{
    const uint32_t color=flat?a.color:(uint32_t(cs[0].q)|(uint32_t(cs[1].q)<<8)|(uint32_t(cs[2].q)<<16));
    gpu.fragment(x,y,color,sample,true,raw,semi,dither);
   }
   if(!flat_u)us.next(area);
   if(!flat_v)vs.next(area);
   if(!flat)for(unsigned ch=0;ch<3;ch++)cs[ch].next(area);
  }
 }
}

// ---- Specialised textured-triangle path -------------------------------------------------------------------------------
// Same arithmetic as render_textured_triangle_generic (exact floor division by `area`, stepped with adds), but:
//  * texture depth, raw, semi-transparent, dither and flat colour are template parameters: no mode branches per pixel,
//    and a flat-colour triangle only steps u and v;
//  * each interpolant is an int32 quotient/remainder pair kept in registers and stepped without a branch. int32 is exact:
//    0 <= r < area <= 2*1023*511 < 2^21 and every interpolant stays in [0,255] for pixels inside the triangle (the caller
//    checks that u and v are bytes; colour channels are bytes by construction);
//  * VRAM pointer, mask flags and blend mode are loaded once per triangle.
struct TexJob{
 Gpu* gpu;Gpu::Vertex a,b,c;int64_t area;int x0,x1,y0,y1;bool flat_u,flat_v;const TexSampler* tex;
};
template<unsigned Depth> inline uint16_t fetch_texel(const TexSampler& t,unsigned u,unsigned v);
template<unsigned Depth> inline uint16_t sample_texel(const TexSampler& t,unsigned u,unsigned v){
 return fetch_texel<Depth>(t,((u&255)&~t.mx)|t.wx,((v&255)&~t.my)|t.wy);
}
template<unsigned Depth> inline uint16_t fetch_texel(const TexSampler& t,unsigned u,unsigned v){ // u,v already windowed
 const uint16_t* row=t.vram+((t.base_y+v)&511)*1024;
 if constexpr(Depth==2)return row[(t.base_x+u)&1023];
 else if constexpr(Depth==1){const unsigned value=row[(t.base_x+(u>>1))&1023];return t.vram[t.palette_row+((t.palette_x+((value>>((u&1)*8))&255))&1023)];}
 else{const unsigned value=row[(t.base_x+(u>>2))&1023];return t.vram[t.palette_row+((t.palette_x+((value>>((u&3)*4))&15))&1023)];}
}
// One interpolant: value q and remainder r of floor(n/area), advanced by (qs,rs) per pixel.
struct Lane{
 int32_t q=0,r=0,qs=0,rs=0;
 void setup(int64_t step,int64_t area){int64_t quotient=step/area,remainder=step%area;if(remainder<0){remainder+=area;quotient--;}qs=int32_t(quotient);rs=int32_t(remainder);}
 // Inside the triangle n is in [0,255*area] with area < 2^21, so a 32-bit division gives the same result and is cheaper.
 void start(int64_t n,int64_t area){const int32_t m=int32_t(n),d=int32_t(area);q=m/d;r=m%d;}
 inline void next(int32_t area){const int32_t sum=r+rs;const int32_t over=-int32_t(sum>=area);r=sum-(area&over);q+=qs-over;}
 // Colour channels change slowly, so the carry is rarely taken and a predicted branch is cheaper than always computing it.
 inline void next_slow(int32_t area){q+=qs;r+=rs;if(r>=area){r-=area;q++;}}
};
#if defined(AVOPS_SSE2)
// One interpolant for eight consecutive pixels. The per-triangle part holds floor(k*step/area) and its remainder for
// k=0..7 plus the same for k=8, so a span starts and advances with adds and compares only (same exact values as Lane).
struct Step8{
 __m128i oq_lo,oq_hi,or_lo,or_hi,qs8,rs8;
 void setup(const Lane& l,int32_t area){
  alignas(16) int32_t q[9],r[9];q[0]=0;r[0]=0;
  for(unsigned k=1;k<9;k++){q[k]=q[k-1]+l.qs;r[k]=r[k-1]+l.rs;if(r[k]>=area){r[k]-=area;q[k]++;}}
  oq_lo=_mm_load_si128(reinterpret_cast<const __m128i*>(q));oq_hi=_mm_load_si128(reinterpret_cast<const __m128i*>(q+4));
  or_lo=_mm_load_si128(reinterpret_cast<const __m128i*>(r));or_hi=_mm_load_si128(reinterpret_cast<const __m128i*>(r+4));
  qs8=_mm_set1_epi32(q[8]);rs8=_mm_set1_epi32(r[8]);
 }
};
struct Wide{
 __m128i q0,q1,r0,r1;
 static void add(__m128i& q,__m128i& r,__m128i dq,__m128i dr,__m128i area,__m128i limit){
  r=_mm_add_epi32(r,dr);const __m128i over=_mm_cmpgt_epi32(r,limit);
  r=_mm_sub_epi32(r,_mm_and_si128(over,area));q=_mm_sub_epi32(_mm_add_epi32(q,dq),over);
 }
 void start(const Lane& l,const Step8& s,__m128i area,__m128i limit){
  q0=q1=_mm_set1_epi32(l.q);r0=r1=_mm_set1_epi32(l.r);
  add(q0,r0,s.oq_lo,s.or_lo,area,limit);add(q1,r1,s.oq_hi,s.or_hi,area,limit);
 }
 void next(const Step8& s,__m128i area,__m128i limit){add(q0,r0,s.qs8,s.rs8,area,limit);add(q1,r1,s.qs8,s.rs8,area,limit);}
 __m128i values()const{return _mm_packs_epi32(q0,q1);}
 void store(Lane& l)const{l.q=_mm_cvtsi128_si32(q0);l.r=_mm_cvtsi128_si32(r0);} // state of the next unprocessed pixel
};
// PS1 semi-transparency for eight packed 5-5-5 pixels, bit for bit the scalar switch in Gpu::fragment/blend555: the operands
// are 5-bit and non-negative, so >>, min, max and saturating subtract on 16-bit lanes give identical results. Bit 15 of the
// result is bit 15 of `value`. Callers decide which lanes take the blended result.
template<unsigned Mode> inline __m128i blend8_mode(__m128i back,__m128i value){
 const __m128i m31=_mm_set1_epi16(31);
 auto channel=[&](__m128i b,__m128i v)->__m128i{
  if constexpr(Mode==0)return _mm_add_epi16(_mm_srli_epi16(b,1),_mm_srli_epi16(v,1));
  else if constexpr(Mode==1)return _mm_min_epi16(_mm_add_epi16(b,v),m31);
  else if constexpr(Mode==2)return _mm_subs_epu16(b,v);
  else return _mm_min_epi16(_mm_add_epi16(b,_mm_srli_epi16(v,2)),m31);
 };
 __m128i out=_mm_and_si128(value,_mm_set1_epi16(short(0x8000)));
 out=_mm_or_si128(out,channel(_mm_and_si128(back,m31),_mm_and_si128(value,m31)));
 out=_mm_or_si128(out,_mm_slli_epi16(channel(_mm_and_si128(_mm_srli_epi16(back,5),m31),_mm_and_si128(_mm_srli_epi16(value,5),m31)),5));
 out=_mm_or_si128(out,_mm_slli_epi16(channel(_mm_and_si128(_mm_srli_epi16(back,10),m31),_mm_and_si128(_mm_srli_epi16(value,10),m31)),10));
 return out;
}
inline __m128i blend8(__m128i back,__m128i value,unsigned mode){ // `mode` is constant for a triangle: the branch always predicts
 switch(mode){case 0:return blend8_mode<0>(back,value);case 1:return blend8_mode<1>(back,value);case 2:return blend8_mode<2>(back,value);default:return blend8_mode<3>(back,value);}
}
#endif
// Per-pixel loop of one row. Kept out of line and small so that its state (two to five interpolants, a few constants) stays
// in registers; inlined into the row setup it competed with the int64 edge arithmetic and spilled.
struct SpanState{
 const TexSampler* tex;uint16_t* out;const int* dither_row;Lane lu,lv,lr,lg,lb;int32_t area;int first,last;bool check_mask;unsigned force,mode;bool vector_ok;
#if defined(AVOPS_SSE2)
 const Step8* step8=nullptr; // u,v,r,g,b
#endif
};
#if defined(_MSC_VER)
#define AVOPS_NOINLINE __declspec(noinline)
#else
#define AVOPS_NOINLINE __attribute__((noinline))
#endif
template<unsigned Depth,bool Raw,bool Semi,bool Dither,bool Flat> AVOPS_NOINLINE void run_span(const SpanState& st){
 const TexSampler tex=*st.tex;uint16_t* const out=st.out;const int* const dither_row=st.dither_row;
 Lane lu=st.lu,lv=st.lv,lr=st.lr,lg=st.lg,lb=st.lb;
 const int32_t area32=st.area;const bool check_mask=st.check_mask;const unsigned force=st.force,mode=st.mode;
 int x=st.first;
#if defined(AVOPS_SSE2)
 // Eight pixels at a time for opaque, non-raw output (the common case): texels and interpolants are produced in order by the
 // scalar code, the modulate / dither / pack / mask / store arithmetic runs on 16-bit lanes. Only taken when the texture page
 // and CLUT cannot overlap the pixels being written (vector_ok), so no texel read can see a write made earlier in this batch.
 {
  if(st.vector_ok&&x+7<=st.last){
   const __m128i m31=_mm_set1_epi16(31),zero=_mm_setzero_si128(),v255=_mm_set1_epi16(255),force_v=_mm_set1_epi16(short(st.force));
   __m128i adj=zero;
   if constexpr(Dither&&!Raw){alignas(16) int16_t a8[8];for(unsigned k=0;k<8;k++)a8[k]=int16_t(dither_row[(unsigned(x)+k)&3]);adj=_mm_load_si128(reinterpret_cast<const __m128i*>(a8));}
   __m128i cr=_mm_set1_epi16(short(lr.q)),cg=_mm_set1_epi16(short(lg.q)),cb=_mm_set1_epi16(short(lb.q)); // Flat: constant
   const __m128i area=_mm_set1_epi32(area32),limit=_mm_set1_epi32(area32-1);
   const __m128i m255=_mm_set1_epi16(255),keep_u=_mm_set1_epi16(short(~tex.mx)),keep_v=_mm_set1_epi16(short(~tex.my));
   const __m128i win_u=_mm_set1_epi16(short(tex.wx)),win_v=_mm_set1_epi16(short(tex.wy));
   Wide u8,v8,r8,g8,b8;
   u8.start(lu,st.step8[0],area,limit);v8.start(lv,st.step8[1],area,limit);
   if constexpr(!Flat&&!Raw){r8.start(lr,st.step8[2],area,limit);g8.start(lg,st.step8[3],area,limit);b8.start(lb,st.step8[4],area,limit);}
   for(;x+7<=st.last;x+=8){
    alignas(16) uint16_t s[8],tu[8],tv[8];
    _mm_store_si128(reinterpret_cast<__m128i*>(tu),_mm_or_si128(_mm_and_si128(_mm_and_si128(u8.values(),m255),keep_u),win_u));
    _mm_store_si128(reinterpret_cast<__m128i*>(tv),_mm_or_si128(_mm_and_si128(_mm_and_si128(v8.values(),m255),keep_v),win_v));
    u8.next(st.step8[0],area,limit);v8.next(st.step8[1],area,limit);
    for(unsigned k=0;k<8;k++)s[k]=fetch_texel<Depth>(tex,tu[k],tv[k]);
    if constexpr(!Flat&&!Raw){
     cr=r8.values();cg=g8.values();cb=b8.values();
     r8.next(st.step8[2],area,limit);g8.next(st.step8[3],area,limit);b8.next(st.step8[4],area,limit);
    }
    const __m128i S=_mm_load_si128(reinterpret_cast<const __m128i*>(s));
    __m128i value;
    if constexpr(Raw)value=S; // raw texels are written as they are (bit 15 included)
    else{
     __m128i r=_mm_srli_epi16(_mm_mullo_epi16(_mm_and_si128(S,m31),cr),4);
     __m128i g=_mm_srli_epi16(_mm_mullo_epi16(_mm_and_si128(_mm_srli_epi16(S,5),m31),cg),4);
     __m128i b=_mm_srli_epi16(_mm_mullo_epi16(_mm_and_si128(_mm_srli_epi16(S,10),m31),cb),4);
     if constexpr(Dither){r=_mm_max_epi16(_mm_add_epi16(r,adj),zero);g=_mm_max_epi16(_mm_add_epi16(g,adj),zero);b=_mm_max_epi16(_mm_add_epi16(b,adj),zero);}
     r=_mm_min_epi16(r,v255);g=_mm_min_epi16(g,v255);b=_mm_min_epi16(b,v255);
     value=_mm_or_si128(_mm_or_si128(_mm_srli_epi16(r,3),_mm_slli_epi16(_mm_srli_epi16(g,3),5)),
                        _mm_or_si128(_mm_slli_epi16(_mm_srli_epi16(b,3),10),_mm_and_si128(S,_mm_set1_epi16(short(0x8000)))));
    }
    const __m128i old=_mm_loadu_si128(reinterpret_cast<const __m128i*>(out+x));
    if constexpr(Semi){ // only texels with bit 15 set are blended with the pixel that is being replaced (loaded before any store of this batch)
     const __m128i blend_lane=_mm_srai_epi16(S,15);
     value=_mm_or_si128(_mm_and_si128(blend_lane,blend8(old,value,st.mode)),_mm_andnot_si128(blend_lane,value));
    }
    value=_mm_or_si128(value,force_v);
    __m128i write=_mm_xor_si128(_mm_cmpeq_epi16(S,zero),_mm_set1_epi32(-1)); // texel != 0
    if(check_mask)write=_mm_andnot_si128(_mm_srai_epi16(old,15),write);      // never overwrite pixels with bit 15 set
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out+x),_mm_or_si128(_mm_and_si128(write,value),_mm_andnot_si128(write,old)));
   }
   u8.store(lu);v8.store(lv);
   if constexpr(!Flat&&!Raw){r8.store(lr);g8.store(lg);b8.store(lb);}
  }
 }
#endif
 for(;x<=st.last;x++){
  const uint16_t sample=sample_texel<Depth>(tex,unsigned(lu.q),unsigned(lv.q));
  if constexpr(Raw&&!Semi){
   if(sample&&!(check_mask&&(out[x]&0x8000)))out[x]=uint16_t(sample|force);
  }else if(sample){
   uint16_t value;
   if constexpr(Raw)value=sample;
   else{
    int c0=(int(sample&31)*lr.q)>>4,c1=(int((sample>>5)&31)*lg.q)>>4,c2=(int((sample>>10)&31)*lb.q)>>4;
    if constexpr(Dither){const int adj=dither_row[x&3];c0=std::clamp(c0+adj,0,255);c1=std::clamp(c1+adj,0,255);c2=std::clamp(c2+adj,0,255);}
    else{c0=std::min(c0,255);c1=std::min(c1,255);c2=std::min(c2,255);}
    value=uint16_t((c0>>3)|((c1>>3)<<5)|((c2>>3)<<10)|(sample&0x8000));
   }
   if constexpr(Semi){
    if(sample&0x8000){
     const unsigned back=out[x];unsigned blended=value&0x8000u;
     switch(mode){
     case 0:for(unsigned s=0;s<15;s+=5)blended|=((((back>>s)&31)>>1)+(((value>>s)&31)>>1))<<s;break;
     case 1:for(unsigned s=0;s<15;s+=5)blended|=unsigned(std::min(int(((back>>s)&31)+((value>>s)&31)),31))<<s;break;
     case 2:for(unsigned s=0;s<15;s+=5)blended|=unsigned(std::max(int((back>>s)&31)-int((value>>s)&31),0))<<s;break;
     default:for(unsigned s=0;s<15;s+=5)blended|=unsigned(std::min(int(((back>>s)&31)+(((value>>s)&31)>>2)),31))<<s;break;
     }
     value=uint16_t(blended);
    }
   }
   if(!(check_mask&&(out[x]&0x8000)))out[x]=uint16_t(value|force);
  }
  lu.next(area32);lv.next(area32);
  if constexpr(!Flat){lr.next_slow(area32);lg.next_slow(area32);lb.next_slow(area32);}
 }
}
template<unsigned Depth,bool Raw,bool Semi,bool Dither,bool Flat> void render_textured_fast(const TexJob& j){
 Gpu& gpu=*j.gpu;const Gpu::Vertex &a=j.a,&b=j.b,&c=j.c;const int64_t area=j.area;
 const bool i0=inclusive(b,c),i1=inclusive(c,a),i2=inclusive(a,b);
 const int64_t t0=i0?0:1,t1=i1?0:1,t2=i2?0:1;
 const Gpu::Vertex origin{j.x0,j.y0,0,0,0};
 auto row0=edge(b,c,origin),row1=edge(c,a,origin),row2=edge(a,b,origin);
 const int64_t step0_x=b.y-c.y,step1_x=c.y-a.y,step2_x=a.y-b.y;
 const int64_t step0_y=c.x-b.x,step1_y=a.x-c.x,step2_y=b.x-a.x;
 const bool vary_u=!j.flat_u,vary_v=!j.flat_v;
 SpanState st;st.tex=j.tex;st.area=int32_t(area);
 const int64_t ca[3]={a.color&255,(a.color>>8)&255,(a.color>>16)&255};
 const int64_t cb[3]={b.color&255,(b.color>>8)&255,(b.color>>16)&255};
 const int64_t cc[3]={c.color&255,(c.color>>8)&255,(c.color>>16)&255};
 if(vary_u)st.lu.setup(step0_x*a.u+step1_x*b.u+step2_x*c.u,area);else st.lu.q=a.u;
 if(vary_v)st.lv.setup(step0_x*a.v+step1_x*b.v+step2_x*c.v,area);else st.lv.q=a.v;
 if constexpr(Flat){st.lr.q=int32_t(ca[0]);st.lg.q=int32_t(ca[1]);st.lb.q=int32_t(ca[2]);}
 else{
  st.lr.setup(step0_x*ca[0]+step1_x*cb[0]+step2_x*cc[0],area);
  st.lg.setup(step0_x*ca[1]+step1_x*cb[1]+step2_x*cc[1],area);
  st.lb.setup(step0_x*ca[2]+step1_x*cb[2]+step2_x*cc[2],area);
 }
 uint16_t* const vram=gpu.vram.data();
 st.check_mask=gpu.check_mask;st.force=gpu.force_mask?0x8000u:0u;st.mode=(gpu.draw_mode>>5)&3;
static constexpr int matrix[4][4]={{-4,0,-3,1},{2,-2,3,-1},{-3,1,-4,0},{3,-1,2,-2}};
 // Vector batches read eight texels before writing eight pixels. Scalar order is write-then-read per pixel, so the two only
 // agree when no destination pixel can be a texel or CLUT entry read by this triangle. Intervals are conservative.
 {
  auto hit=[](int a0,int a1,int b0,int len,int modulus){ // [a0,a1] vs [b0,b0+len-1] (wrapping interval counts as the full range)
   if(b0+len>modulus)return true;
   return a0<=b0+len-1&&b0<=a1;};
  const TexSampler& t=*j.tex;
  const int width_halfwords=Depth==0?64:Depth==1?128:256;
  bool overlap=hit(j.x0,j.x1,int(t.base_x),width_halfwords,1024)&&hit(j.y0,j.y1,int(t.base_y),256,512);
  if constexpr(Depth<2){
   overlap=overlap||(hit(j.x0,j.x1,int(t.palette_x),Depth==0?16:256,1024)&&hit(j.y0,j.y1,int(t.palette_row/1024),1,512));
  }
  st.vector_ok=!overlap;
 }
 const int64_t width=j.x1-j.x0;
#if defined(AVOPS_SSE2)
 Step8 step8[5];
 {
  if(st.vector_ok&&width>=7){
   step8[0].setup(st.lu,st.area);step8[1].setup(st.lv,st.area);
   if constexpr(!Flat&&!Raw){step8[2].setup(st.lr,st.area);step8[3].setup(st.lg,st.area);step8[4].setup(st.lb,st.area);}
   st.step8=step8;
  }
 }
#endif
 for(int y=j.y0;y<=j.y1;y++,row0+=step0_y,row1+=step1_y,row2+=step2_y){
  int64_t lo=0,hi=width;
  if(!clip_edge(row0,step0_x,t0,lo,hi)||!clip_edge(row1,step1_x,t1,lo,hi)||!clip_edge(row2,step2_x,t2,lo,hi)||lo>hi)continue;
  const int64_t w0=row0+step0_x*lo,w1=row1+step1_x*lo,w2=row2+step2_x*lo;
  if(vary_u)st.lu.start(w0*a.u+w1*b.u+w2*c.u,area);
  if(vary_v)st.lv.start(w0*a.v+w1*b.v+w2*c.v,area);
  if constexpr(!Flat){st.lr.start(w0*ca[0]+w1*cb[0]+w2*cc[0],area);st.lg.start(w0*ca[1]+w1*cb[1]+w2*cc[1],area);st.lb.start(w0*ca[2]+w1*cb[2]+w2*cc[2],area);}
  st.first=j.x0+int(lo);st.last=j.x0+int(hi);st.out=vram+size_t(y)*1024;st.dither_row=matrix[y&3];
  run_span<Depth,Raw,Semi,Dither,Flat>(st);
 }
}
using TexFn=void(*)(const TexJob&);
template<unsigned Depth,bool Flat> TexFn pick_fast(bool raw,bool semi,bool dither){
 if(raw){
  if(semi)return dither?render_textured_fast<Depth,true,true,true,Flat>:render_textured_fast<Depth,true,true,false,Flat>;
  return dither?render_textured_fast<Depth,true,false,true,Flat>:render_textured_fast<Depth,true,false,false,Flat>;
 }
 if(semi)return dither?render_textured_fast<Depth,false,true,true,Flat>:render_textured_fast<Depth,false,true,false,Flat>;
 return dither?render_textured_fast<Depth,false,false,true,Flat>:render_textured_fast<Depth,false,false,false,Flat>;
}
void render_textured_triangle(Gpu& gpu,Gpu::Vertex a,Gpu::Vertex b,Gpu::Vertex c,int64_t area,int x0,int x1,int y0,int y1,uint16_t clut,bool flat,bool raw,bool semi,bool dither){
 if(x0>x1||y0>y1)return;
 const TexSampler tex(gpu,clut);
 if(tex.blank)return; // every texel reads 0, which is never drawn
 const auto byte=[](int v){return unsigned(v)<256u;};
 if(!(byte(a.u)&&byte(b.u)&&byte(c.u)&&byte(a.v)&&byte(b.v)&&byte(c.v))||area>=(int64_t(1)<<21)){
  render_textured_triangle_generic(gpu,a,b,c,area,x0,x1,y0,y1,clut,flat,raw,semi,dither);return;
 }
 const TexJob job{&gpu,a,b,c,area,x0,x1,y0,y1,a.u==b.u&&a.u==c.u,a.v==b.v&&a.v==c.v,&tex};
 const unsigned depth=tex.depth>2?2u:tex.depth;
 const TexFn fn=flat?(depth==0?pick_fast<0,true>(raw,semi,dither):depth==1?pick_fast<1,true>(raw,semi,dither):pick_fast<2,true>(raw,semi,dither))
                    :(depth==0?pick_fast<0,false>(raw,semi,dither):depth==1?pick_fast<1,false>(raw,semi,dither):pick_fast<2,false>(raw,semi,dither));
 fn(job);
}
#else
// Reference implementation (per-pixel inside test and divisions); build with -DAVOPSEMU_TEXTURED_TRIANGLE_REFERENCE to compare.
void render_textured_triangle(Gpu& gpu,Gpu::Vertex a,Gpu::Vertex b,Gpu::Vertex c,int64_t area,int x0,int x1,int y0,int y1,uint16_t clut,bool flat,bool raw,bool semi,bool dither){
 const bool i0=inclusive(b,c),i1=inclusive(c,a),i2=inclusive(a,b);
 const Gpu::Vertex origin{x0,y0,0,0,0};
 auto row0=edge(b,c,origin),row1=edge(c,a,origin),row2=edge(a,b,origin);
 const int64_t step0_x=b.y-c.y,step1_x=c.y-a.y,step2_x=a.y-b.y;
 const int64_t step0_y=c.x-b.x,step1_y=a.x-c.x,step2_y=b.x-a.x;
 const bool flat_u=a.u==b.u&&a.u==c.u,flat_v=a.v==b.v&&a.v==c.v;
 if(flat){
  const int64_t u_step=step0_x*a.u+step1_x*b.u+step2_x*c.u;
  const int64_t v_step=step0_x*a.v+step1_x*b.v+step2_x*c.v;
  for(int y=y0;y<=y1;y++){
   auto w0=row0,w1=row1,w2=row2;
   int64_t u_numerator=flat_u?0:row0*a.u+row1*b.u+row2*c.u;
   int64_t v_numerator=flat_v?0:row0*a.v+row1*b.v+row2*c.v;
   for(int x=x0;x<=x1;x++){
    if(w0>=0&&w1>=0&&w2>=0&&(w0!=0||i0)&&(w1!=0||i1)&&(w2!=0||i2)){
     const unsigned u=flat_u?unsigned(a.u):unsigned(u_numerator/area);
     const unsigned v=flat_v?unsigned(a.v):unsigned(v_numerator/area);
     gpu.fragment(x,y,a.color,gpu.texel(u,v,clut),true,raw,semi,dither);
    }
    w0+=step0_x;w1+=step1_x;w2+=step2_x;
    u_numerator+=u_step;v_numerator+=v_step;
   }
   row0+=step0_y;row1+=step1_y;row2+=step2_y;
  }
  return;
 }
 const std::array<int64_t,3> color_a{{int64_t(a.color&255),int64_t((a.color>>8)&255),int64_t((a.color>>16)&255)}};
 const std::array<int64_t,3> color_b{{int64_t(b.color&255),int64_t((b.color>>8)&255),int64_t((b.color>>16)&255)}};
 const std::array<int64_t,3> color_c{{int64_t(c.color&255),int64_t((c.color>>8)&255),int64_t((c.color>>16)&255)}};
 std::array<int64_t,3> color_step{};
 for(unsigned channel=0;channel<3;channel++)color_step[channel]=step0_x*color_a[channel]+step1_x*color_b[channel]+step2_x*color_c[channel];
 for(int y=y0;y<=y1;y++){
  auto w0=row0,w1=row1,w2=row2;
  std::array<int64_t,3> color_numerator{};
  for(unsigned channel=0;channel<3;channel++)color_numerator[channel]=row0*color_a[channel]+row1*color_b[channel]+row2*color_c[channel];
  for(int x=x0;x<=x1;x++){
   if(w0>=0&&w1>=0&&w2>=0&&(w0!=0||i0)&&(w1!=0||i1)&&(w2!=0||i2)){
    const uint32_t color=uint32_t(color_numerator[0]/area)|(uint32_t(color_numerator[1]/area)<<8)|(uint32_t(color_numerator[2]/area)<<16);
    const unsigned u=flat_u?unsigned(a.u):unsigned((w0*a.u+w1*b.u+w2*c.u)/area);
    const unsigned v=flat_v?unsigned(a.v):unsigned((w0*a.v+w1*b.v+w2*c.v)/area);
    gpu.fragment(x,y,color,gpu.texel(u,v,clut),true,raw,semi,dither);
   }
   w0+=step0_x;w1+=step1_x;w2+=step2_x;
   for(unsigned channel=0;channel<3;channel++)color_numerator[channel]+=color_step[channel];
  }
  row0+=step0_y;row1+=step1_y;row2+=step2_y;
 }
}
#endif
}
uint16_t Gpu::texel(unsigned u,unsigned v,uint16_t clut)const{
 if((draw_mode&0x800)&&allow_texture_y512)return 0;
 const unsigned mx=(texture_window&31)*8,my=((texture_window>>5)&31)*8;
 u=((u&255)&~mx)|((((texture_window>>10)&31)*8)&mx);
 v=((v&255)&~my)|((((texture_window>>15)&31)*8)&my);
 const unsigned base_x=(draw_mode&15)*64,base_y=((draw_mode>>4)&1)*256;
 const unsigned depth=(draw_mode>>7)&3;
 const unsigned divisor=depth==0?4:depth==1?2:1;
 uint16_t value=vram[((base_y+v)&511)*1024+((base_x+u/divisor)&1023)];
 if(depth<2){
  const unsigned index=depth==0?(value>>((u&3)*4))&15:(value>>((u&1)*8))&255;
  value=vram[((clut>>6)&511)*1024+(((clut&63)*16+index)&1023)];
 }
 return value;
}
void Gpu::fragment(int x,int y,uint32_t color,uint16_t texture,bool textured,bool raw,bool semi,bool dither){
 if(textured&&texture==0)return;
 uint16_t value;
 if(textured&&raw)value=texture;
 else{
  static constexpr int matrix[4][4]={{-4,0,-3,1},{2,-2,3,-1},{-3,1,-4,0},{3,-1,2,-2}};
  int c0=int(color&255),c1=int((color>>8)&255),c2=int((color>>16)&255);
  if(textured){ // texel (5 bit) * colour (8 bit) / 16; both non-negative, so the shift equals the old division
   c0=(int(texture&31)*c0)>>4;c1=(int((texture>>5)&31)*c1)>>4;c2=(int((texture>>10)&31)*c2)>>4;
  }
  if(dither){
   const int adjustment=matrix[y&3][x&3];
   c0=std::clamp(c0+adjustment,0,255);c1=std::clamp(c1+adjustment,0,255);c2=std::clamp(c2+adjustment,0,255);
  }else{c0=std::min(c0,255);c1=std::min(c1,255);c2=std::min(c2,255);} // no dither: values are already >=0
  value=uint16_t((c0>>3)|((c1>>3)<<5)|((c2>>3)<<10));
  if(textured)value|=texture&0x8000;
 }
 const unsigned index=unsigned(y*1024+x);
 if(semi&&(!textured||(texture&0x8000))){
  // Blend mode is selected once (not per channel); operands are 5-bit and non-negative so >> equals the old /.
  const unsigned back=vram[index];unsigned blended=value&0x8000u;
  switch((draw_mode>>5)&3){
  case 0:for(unsigned s=0;s<15;s+=5)blended|=((((back>>s)&31)>>1)+(((value>>s)&31)>>1))<<s;break;
  case 1:for(unsigned s=0;s<15;s+=5)blended|=unsigned(std::min(int(((back>>s)&31)+((value>>s)&31)),31))<<s;break;
  case 2:for(unsigned s=0;s<15;s+=5)blended|=unsigned(std::max(int((back>>s)&31)-int((value>>s)&31),0))<<s;break;
  default:for(unsigned s=0;s<15;s+=5)blended|=unsigned(std::min(int(((back>>s)&31)+(((value>>s)&31)>>2)),31))<<s;break;
  }
  value=uint16_t(blended);
 }
 pixel(index,value);
}
namespace {
// Fast path for untextured triangle pixels. Same result as Gpu::fragment(textured=false), but dithering, clamping and
// the >>3 are one table read, and the semi/dither decisions are made once per span instead of once per pixel.
struct DitherLut{
 uint8_t v[5][4][256]; // rows 0..3: PS1 4x4 dither matrix; row 4: no dithering
 constexpr DitherLut():v{}{
  constexpr int matrix[4][4]={{-4,0,-3,1},{2,-2,3,-1},{-3,1,-4,0},{3,-1,2,-2}};
  for(int y=0;y<5;y++)for(int x=0;x<4;x++)for(int c=0;c<256;c++){
   const int a=c+(y<4?matrix[y][x]:0);v[y][x][c]=uint8_t((a<0?0:a>255?255:a)>>3);
  }
 }
};
constexpr DitherLut dither_lut{};
inline uint16_t blend555(unsigned back,unsigned value,unsigned mode){
 unsigned out=value&0x8000u;
 switch(mode){
 case 0:for(unsigned s=0;s<15;s+=5)out|=((((back>>s)&31)>>1)+(((value>>s)&31)>>1))<<s;break;
 case 1:for(unsigned s=0;s<15;s+=5)out|=unsigned(std::min(int(((back>>s)&31)+((value>>s)&31)),31))<<s;break;
 case 2:for(unsigned s=0;s<15;s+=5)out|=unsigned(std::max(int((back>>s)&31)-int((value>>s)&31),0))<<s;break;
 default:for(unsigned s=0;s<15;s+=5)out|=unsigned(std::min(int(((back>>s)&31)+(((value>>s)&31)>>2)),31))<<s;break;
 }
 return uint16_t(out);
}

#ifndef AVOPSEMU_TEXTURED_TRIANGLE_REFERENCE
// ---- Untextured triangles (flat or Gouraud, optional dither / semi-transparency / mask) -----------------------------------
// Same scheme as the textured fast path: per row the inside interval is solved once, each colour channel is an int32
// quotient/remainder pair (exact floor division stepped with adds), and eight pixels per iteration are shaded with SSE2.
// Untextured triangles cannot read what they write, so there is no overlap condition. Pixel values equal Gpu::fragment():
// per channel clamp(c+dither,0,255)>>3, then blend555 when semi-transparent, then the mask rules of Gpu::pixel().
struct UntexSpan{
 uint16_t* out;const uint8_t (*lut)[256];const int* dither_row;Lane lr,lg,lb;int32_t area;uint32_t flat_color;
 int first,last;bool check_mask;unsigned force,mode;
#if defined(AVOPS_SSE2)
 const Step8* step8=nullptr; // r,g,b (Gouraud only)
#endif
};
template<bool Semi,bool Dither,bool Flat> AVOPS_NOINLINE void run_span_untextured(const UntexSpan& st){
 uint16_t* const out=st.out;const uint8_t (*const lut)[256]=st.lut;
 Lane lr=st.lr,lg=st.lg,lb=st.lb;
 const int32_t area32=st.area;const bool check_mask=st.check_mask;const unsigned force=st.force,mode=st.mode;
 int x=st.first;
#if defined(AVOPS_SSE2)
 if(x+7<=st.last){
  const __m128i zero=_mm_setzero_si128(),v255=_mm_set1_epi16(255),force_v=_mm_set1_epi16(short(force));
  __m128i adj=zero;
  if constexpr(Dither){alignas(16) int16_t a8[8];for(unsigned k=0;k<8;k++)a8[k]=int16_t(st.dither_row[(unsigned(x)+k)&3]);adj=_mm_load_si128(reinterpret_cast<const __m128i*>(a8));}
  __m128i cr=_mm_set1_epi16(short(lr.q)),cg=_mm_set1_epi16(short(lg.q)),cb=_mm_set1_epi16(short(lb.q)); // Flat: constant
  const __m128i area=_mm_set1_epi32(area32),limit=_mm_set1_epi32(area32-1);
  Wide r8,g8,b8;
  if constexpr(!Flat){r8.start(lr,st.step8[0],area,limit);g8.start(lg,st.step8[1],area,limit);b8.start(lb,st.step8[2],area,limit);}
  for(;x+7<=st.last;x+=8){
   if constexpr(!Flat){
    cr=r8.values();cg=g8.values();cb=b8.values();
    r8.next(st.step8[0],area,limit);g8.next(st.step8[1],area,limit);b8.next(st.step8[2],area,limit);
   }
   __m128i r=cr,g=cg,b=cb; // interpolated channels are weighted means of bytes, so already in [0,255]
   if constexpr(Dither){ // clamp(c+adjustment,0,255): the adjustment is in [-4,3]
    r=_mm_min_epi16(_mm_max_epi16(_mm_add_epi16(r,adj),zero),v255);g=_mm_min_epi16(_mm_max_epi16(_mm_add_epi16(g,adj),zero),v255);b=_mm_min_epi16(_mm_max_epi16(_mm_add_epi16(b,adj),zero),v255);
   }
   __m128i value=_mm_or_si128(_mm_or_si128(_mm_srli_epi16(r,3),_mm_slli_epi16(_mm_srli_epi16(g,3),5)),_mm_slli_epi16(_mm_srli_epi16(b,3),10));
   __m128i old=zero;
   if constexpr(Semi){old=_mm_loadu_si128(reinterpret_cast<const __m128i*>(out+x));value=blend8(old,value,mode);}
   value=_mm_or_si128(value,force_v);
   if(check_mask){ // never overwrite pixels with bit 15 set
    if constexpr(!Semi)old=_mm_loadu_si128(reinterpret_cast<const __m128i*>(out+x));
    const __m128i keep=_mm_srai_epi16(old,15);
    value=_mm_or_si128(_mm_and_si128(keep,old),_mm_andnot_si128(keep,value));
   }
   _mm_storeu_si128(reinterpret_cast<__m128i*>(out+x),value);
  }
  if constexpr(!Flat){r8.store(lr);g8.store(lg);b8.store(lb);} // state of the next unprocessed pixel
 }
#endif
 for(;x<=st.last;x++){
  const uint32_t color=Flat?st.flat_color:(uint32_t(lr.q)|(uint32_t(lg.q)<<8)|(uint32_t(lb.q)<<16));
  const auto& row=lut[x&3];
  uint16_t value=uint16_t(row[color&255]|(row[(color>>8)&255]<<5)|(row[(color>>16)&255]<<10));
  if constexpr(Semi)value=blend555(out[x],value,mode);
  if(!(check_mask&&(out[x]&0x8000)))out[x]=uint16_t(value|force);
  if constexpr(!Flat){lr.next_slow(area32);lg.next_slow(area32);lb.next_slow(area32);}
 }
}
using UntexFn=void(*)(const UntexSpan&);
template<bool Semi,bool Dither> UntexFn pick_untextured_flat(bool flat){return flat?run_span_untextured<Semi,Dither,true>:run_span_untextured<Semi,Dither,false>;}
UntexFn pick_untextured(bool flat,bool semi,bool dither){
 if(semi)return dither?pick_untextured_flat<true,true>(flat):pick_untextured_flat<true,false>(flat);
 return dither?pick_untextured_flat<false,true>(flat):pick_untextured_flat<false,false>(flat);
}
void render_untextured_triangle(Gpu& gpu,Gpu::Vertex a,Gpu::Vertex b,Gpu::Vertex c,int64_t area,int x0,int x1,int y0,int y1,bool flat,bool semi,bool dither){
 static constexpr int matrix[4][4]={{-4,0,-3,1},{2,-2,3,-1},{-3,1,-4,0},{3,-1,2,-2}};
 static constexpr int no_dither[4]={0,0,0,0};
 const bool i0=inclusive(b,c),i1=inclusive(c,a),i2=inclusive(a,b);
 const int64_t t0=i0?0:1,t1=i1?0:1,t2=i2?0:1;
 const Gpu::Vertex origin{x0,y0,0,0,0};
 auto row0=edge(b,c,origin),row1=edge(c,a,origin),row2=edge(a,b,origin);
 const int64_t step0_x=b.y-c.y,step1_x=c.y-a.y,step2_x=a.y-b.y;
 const int64_t step0_y=c.x-b.x,step1_y=a.x-c.x,step2_y=b.x-a.x;
 const int64_t ca[3]={a.color&255,(a.color>>8)&255,(a.color>>16)&255};
 const int64_t cb[3]={b.color&255,(b.color>>8)&255,(b.color>>16)&255};
 const int64_t cc[3]={c.color&255,(c.color>>8)&255,(c.color>>16)&255};
 // Triangle extents are < 1024x512 (checked by the caller), so area < 2^20 and every numerator below 255*area fits in int32.
 UntexSpan st;st.area=int32_t(area);st.flat_color=a.color;
 if(flat){st.lr.q=int32_t(ca[0]);st.lg.q=int32_t(ca[1]);st.lb.q=int32_t(ca[2]);}
 else{
  st.lr.setup(step0_x*ca[0]+step1_x*cb[0]+step2_x*cc[0],area);
  st.lg.setup(step0_x*ca[1]+step1_x*cb[1]+step2_x*cc[1],area);
  st.lb.setup(step0_x*ca[2]+step1_x*cb[2]+step2_x*cc[2],area);
 }
 st.check_mask=gpu.check_mask;st.force=gpu.force_mask?0x8000u:0u;st.mode=(gpu.draw_mode>>5)&3;
 uint16_t* const vram=gpu.vram.data();
 const int64_t width=x1-x0;
 const bool plain=!semi&&!dither;
 const uint16_t flat_value=uint16_t(opaque_rgb(a.color)|(gpu.force_mask?0x8000:0));
#if defined(AVOPS_SSE2)
 Step8 step8[3];
 if(!flat&&width>=7){step8[0].setup(st.lr,st.area);step8[1].setup(st.lg,st.area);step8[2].setup(st.lb,st.area);st.step8=step8;}
#endif
 const UntexFn fn=pick_untextured(flat,semi,dither);
 for(int y=y0;y<=y1;y++,row0+=step0_y,row1+=step1_y,row2+=step2_y){
  int64_t lo=0,hi=width;
  if(!clip_edge(row0,step0_x,t0,lo,hi)||!clip_edge(row1,step1_x,t1,lo,hi)||!clip_edge(row2,step2_x,t2,lo,hi)||lo>hi)continue;
  const int first=x0+int(lo),last=x0+int(hi);
  if(flat&&plain&&!st.check_mask){ // opaque flat span: one fill
   std::fill_n(vram+size_t(y)*1024+first,last-first+1,flat_value);
   continue;
  }
  if(!flat){
   const int64_t w0=row0+step0_x*lo,w1=row1+step1_x*lo,w2=row2+step2_x*lo;
   st.lr.start(w0*ca[0]+w1*cb[0]+w2*cc[0],area);st.lg.start(w0*ca[1]+w1*cb[1]+w2*cc[1],area);st.lb.start(w0*ca[2]+w1*cb[2]+w2*cc[2],area);
  }
  st.first=first;st.last=last;st.out=vram+size_t(y)*1024;
  st.lut=dither_lut.v[dither?y&3:4];st.dither_row=dither?matrix[y&3]:no_dither;
  fn(st);
 }
}
#endif
}
void Gpu::render_triangle(Vertex a,Vertex b,Vertex c,uint16_t clut,bool textured,bool raw,bool semi,bool dither){
 ScopedGpuRasterTimer raster_timer(raster_time_ns);
 int64_t area=edge(a,b,c);if(!area)return;
 if(std::max({a.x,b.x,c.x})-std::min({a.x,b.x,c.x})>=1024||std::max({a.y,b.y,c.y})-std::min({a.y,b.y,c.y})>=512)return;
 if(area<0){std::swap(b,c);area=-area;}
 const int x0=std::max({0,left,std::min({a.x,b.x,c.x})}),x1=std::min({1023,right,std::max({a.x,b.x,c.x})});
 const int y0=std::max({0,top,std::min({a.y,b.y,c.y})}),y1=std::min({511,bottom,std::max({a.y,b.y,c.y})});
 if(backend){submit_triangle(a,b,c,area,x0,x1,y0,y1,clut,textured,raw,semi,dither);return;}
 const bool flat=(a.color&0xffffff)==(b.color&0xffffff)&&(a.color&0xffffff)==(c.color&0xffffff);
 if(textured){
   render_textured_triangle(*this,a,b,c,area,x0,x1,y0,y1,clut,flat,raw,semi,dither);
  return;
 }
 if(x0>x1||y0>y1)return;
#ifndef AVOPSEMU_TEXTURED_TRIANGLE_REFERENCE
 render_untextured_triangle(*this,a,b,c,area,x0,x1,y0,y1,flat,semi,dither);
 return;
#endif
 // Reference path (-DAVOPSEMU_TEXTURED_TRIANGLE_REFERENCE only): per row, solve the inside interval once (no per-pixel edge
 // test) and step the colour with exact add-only division (no per-pixel int64 divide).
 const bool i0=inclusive(b,c),i1=inclusive(c,a),i2=inclusive(a,b);
 const int64_t t0=i0?0:1,t1=i1?0:1,t2=i2?0:1;
 const Vertex origin{x0,y0,0,0,0};
 auto row0=edge(b,c,origin),row1=edge(c,a,origin),row2=edge(a,b,origin);
 const int64_t step0_x=b.y-c.y,step1_x=c.y-a.y,step2_x=a.y-b.y;
 const int64_t step0_y=c.x-b.x,step1_y=a.x-c.x,step2_y=b.x-a.x;
 const int64_t ca[3]={a.color&255,(a.color>>8)&255,(a.color>>16)&255};
 const int64_t cb[3]={b.color&255,(b.color>>8)&255,(b.color>>16)&255};
 const int64_t cc[3]={c.color&255,(c.color>>8)&255,(c.color>>16)&255};
 DivStep cs[3];
 if(!flat)for(unsigned ch=0;ch<3;ch++)cs[ch].setup(step0_x*ca[ch]+step1_x*cb[ch]+step2_x*cc[ch],area);
 const int64_t width=x1-x0;
 const bool plain=!semi&&!dither;
 const uint16_t flat_value=uint16_t(opaque_rgb(a.color)|(force_mask?0x8000:0));
 for(int y=y0;y<=y1;y++,row0+=step0_y,row1+=step1_y,row2+=step2_y){
  int64_t lo=0,hi=width;
  if(!clip_edge(row0,step0_x,t0,lo,hi)||!clip_edge(row1,step1_x,t1,lo,hi)||!clip_edge(row2,step2_x,t2,lo,hi)||lo>hi)continue;
  const int first=x0+int(lo),last=x0+int(hi);
  if(flat&&plain&&!check_mask){ // opaque flat span: one fill
   std::fill_n(vram.begin()+(y*1024+first),last-first+1,flat_value);
   continue;
  }
  if(!flat){
   const int64_t w0=row0+step0_x*lo,w1=row1+step1_x*lo,w2=row2+step2_x*lo;
   for(unsigned ch=0;ch<3;ch++)cs[ch].start(w0*ca[ch]+w1*cb[ch]+w2*cc[ch],area);
  }
  for(int x=first;x<=last;x++){
   const uint32_t color=flat?a.color:(uint32_t(cs[0].q)|(uint32_t(cs[1].q)<<8)|(uint32_t(cs[2].q)<<16));
   if(plain)pixel(unsigned(y*1024+x),opaque_rgb(color));
   else{
    const auto& row=dither_lut.v[dither?y&3:4][x&3];
    uint16_t value=uint16_t(row[color&255]|(row[(color>>8)&255]<<5)|(row[(color>>16)&255]<<10));
    const unsigned index=unsigned(y*1024+x);
    if(semi)value=blend555(vram[index],value,(draw_mode>>5)&3);
    pixel(index,value);
   }
   if(!flat)for(unsigned ch=0;ch<3;ch++)cs[ch].next(area);
  }
 }
}
void Gpu::polygon_packet(){
 const unsigned op=packet[0]>>24,n=(op&8)?4:3;const bool textured=op&4,gouraud=op&16,raw=op&1,semi=op&2;
 std::array<Vertex,4> vertices{};unsigned cursor=1;uint16_t clut=0;
 for(unsigned i=0;i<n;i++){
  auto& v=vertices[i];v.color=i&&gouraud?packet[cursor++]:packet[0];
  const uint32_t xy=packet[cursor++];v.x=sx11(xy)+offset_x;v.y=sx11(xy>>16)+offset_y;
  if(textured){const uint32_t uv=packet[cursor++];v.u=uv&255;v.v=(uv>>8)&255;
   if(i==0)clut=uint16_t(uv>>16);
   if(i==1){draw_mode=(draw_mode&~0x1ffu)|((uv>>16)&0x1ff);status=(status&~0x1ffu)|(draw_mode&0x1ff);}
  }
 }
 const bool dither=(draw_mode&0x200)&&(gouraud||(textured&&!raw));
 render_triangle(vertices[0],vertices[1],vertices[2],clut,textured,raw,semi,dither);
 if(n==4)render_triangle(vertices[1],vertices[2],vertices[3],clut,textured,raw,semi,dither);
}
void Gpu::rectangle_packet(){
 ScopedGpuRasterTimer raster_timer(raster_time_ns);
 const unsigned op=packet[0]>>24;const bool textured=op&4,raw=op&1,semi=op&2;
 const int x=sx11(packet[1])+offset_x,y=sx11(packet[1]>>16)+offset_y;
 unsigned w=1,h=1;const unsigned size=(op>>3)&3;
 if(!size){const uint32_t wh=packet[textured?3:2];w=wh&1023;h=(wh>>16)&511;}
 else if(size==2)w=h=8;else if(size==3)w=h=16;
 const unsigned u=textured?packet[2]&255:0,v=textured?(packet[2]>>8)&255:0;
 const uint16_t clut=textured?uint16_t(packet[2]>>16):0;
 const int du=(draw_mode&0x1000)?-1:1,dv=(draw_mode&0x2000)?-1:1;
 const int x0=std::max({0,left,x}),x1=std::min({1023,right,x+int(w)-1});
 const int y0=std::max({0,top,y}),y1=std::min({511,bottom,y+int(h)-1});
 if(backend){submit_rectangle(x,y,x0,x1,y0,y1,u,v,du,dv,clut,packet[0],textured,raw,semi);return;}
 if(!textured&&!semi&&!check_mask&&x0<=x1&&y0<=y1){
  const auto color=uint16_t(opaque_rgb(packet[0])|(force_mask?0x8000:0));
  for(int py=y0;py<=y1;py++)std::fill_n(vram.begin()+py*1024+x0,x1-x0+1,color);
  return;
 }
 // Hoist texture-window/page/CLUT address arithmetic, but read VRAM per pixel.
 // Live reads preserve framebuffer/texture feedback and palette overlap ordering.
 if(textured&&x0<=x1&&y0<=y1&&(x1-x0+1)*(y1-y0+1)>=128){
  if((draw_mode&0x800)&&allow_texture_y512)return;
  const unsigned mx=(texture_window&31)*8,my=((texture_window>>5)&31)*8;
  const unsigned wx=((texture_window>>10)&31)*8&mx,wy=((texture_window>>15)&31)*8&my;
  const unsigned bx=(draw_mode&15)*64,by=((draw_mode>>4)&1)*256,depth=(draw_mode>>7)&3;
  const unsigned divide=depth==0?2:depth==1?1:0;
  const unsigned palette_y=((clut>>6)&511)*1024,palette_x=(clut&63)*16;
  std::array<unsigned,1024> words;std::array<unsigned char,1024> shifts;
  for(int px=x0;px<=x1;px++){
   const unsigned tu=((unsigned(int(u)+(px-x)*du)&255)&~mx)|wx;
   words[px-x0]=(bx+(tu>>divide))&1023;
   shifts[px-x0]=static_cast<unsigned char>(depth==0?(tu&3)*4:(tu&1)*8);
  }
  for(int py=y0;py<=y1;py++){
   const unsigned tv=((unsigned(int(v)+(py-y)*dv)&255)&~my)|wy,row=((by+tv)&511)*1024;
   for(int px=x0;px<=x1;px++){
    uint16_t sample=vram[row+words[px-x0]];
    if(depth<2){const unsigned index=(sample>>shifts[px-x0])&(depth==0?15:255);sample=vram[palette_y+((palette_x+index)&1023)];}
    if(raw&&!semi){if(sample)pixel(unsigned(py*1024+px),sample);}
    else fragment(px,py,packet[0],sample,true,raw,semi,false);
   }
  }
  return;
 }
 for(int py=y0;py<=y1;py++)for(int px=x0;px<=x1;px++){
  const uint16_t sample=textured?texel(unsigned(int(u)+(px-x)*du),unsigned(int(v)+(py-y)*dv),clut):0;
  if(!textured&&!semi)pixel(unsigned(py*1024+px),opaque_rgb(packet[0]));
  else fragment(px,py,packet[0],sample,textured,raw,semi,false);
 }
}
}

#include "core.hpp"
namespace ps1 {
unsigned install_texture_demo(Bus& bus){
 bus.gpu.reset();unsigned n=0;
 auto emit=[&](uint32_t word){bus.write32(n++*4,word);};
 emit(0x3c081f80);emit(0x35081810);
 auto send=[&](uint32_t word){emit(0x3c090000|(word>>16));emit(0x35290000|(word&65535));emit(0xad090000);};
 auto xy=[](unsigned x,unsigned y){return x|(y<<16);};
 send(0x02201810);send(0);send(xy(320,240));
 send(0xe3000000);send(0xe4000000|319|(239<<10));send(0xe5000000);send(0xe6000000);
 // Original 8x8 checkerboard uploaded through actual GP0 CPU-to-VRAM commands.
 send(0xa0000000);send(640);send(xy(8,8));
 for(unsigned y=0;y<8;y++)for(unsigned x=0;x<8;x+=2){
  const uint16_t a=((x/2+y/2)&1)?0x7c1f:0x03ff;
  const uint16_t b=(((x+1)/2+y/2)&1)?0x7c1f:0x03ff;
  send(uint32_t(a)|(uint32_t(b)<<16));
 }
 auto quad=[&](unsigned x,unsigned y,uint32_t color){
  send(0x2c000000|color);send(xy(x,y));send(0);send(xy(x+120,y));send((0x10au<<16)|8);
  send(xy(x,y+120));send(8<<8);send(xy(x+120,y+120));send(8|(8<<8));
 };
 quad(24,24,0x808080);quad(176,24,0x404040);
 send(0xe100010a);
 send(0x65000000);send(xy(24,176));send(0);send(xy(8,8));
 send(0x6000c0ff);send(xy(48,176));send(xy(96,16));
 send(0xe100012a);send(0x620000ff);send(xy(96,184));send(xy(96,24));
 return n;
}
}
