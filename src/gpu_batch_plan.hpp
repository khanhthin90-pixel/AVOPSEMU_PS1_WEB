#pragma once
// Decides which GPU primitives may share one draw call.
//
// Inside a single Direct3D 11 draw call, pixel-shader invocations that touch a UAV are NOT ordered. PS1 semantics are strictly
// sequential, so two primitives may share a draw call only if no ordering-sensitive hazard exists between them:
//   RAW  a later primitive reads (texture page / CLUT) a VRAM area an earlier one wrote          -> always split
//   WAR  a later primitive writes a VRAM area an earlier one reads                               -> always split
//   WAW  both write overlapping pixels                                                           -> split, unless `ordered_writes`
// `ordered_writes` is true when the pixel shader accesses VRAM through a Rasterizer Ordered View (ROV): the hardware then
// guarantees that overlapping invocations of the SAME pixel run in primitive order, which removes WAW (and the same-pixel
// read-modify-write of mask/semi-transparency) as a reason to split. ROVs order only accesses to the invocation's own pixel
// coordinate, so texture/CLUT reads of other coordinates (RAW/WAR) can never be made safe by ROV and still split.
// Pure C++, no Windows headers: tests/gpu_batch_plan_tests.cpp runs it on any platform.
#include "gpu_backend.hpp"
#include <vector>
namespace ps1 {
struct BatchRect{int x0=0,y0=0,x1=-1,y1=-1;};
inline bool batch_overlap(const BatchRect& a,const BatchRect& b){return a.x0<=b.x1&&b.x0<=a.x1&&a.y0<=b.y1&&b.y0<=a.y1;}
// VRAM areas a primitive samples: the texture page (and the CLUT row for 4/8-bit). A page that would wrap the 1024x512 VRAM
// is treated as "reads everything".
struct BatchReads{BatchRect rect[2];unsigned count=0;};
inline BatchReads batch_reads_of(const GpuPrim& p){
 BatchReads r;
 const unsigned kind=(uint32_t(p.flags)>>gpu_prim::kind_shift)&15;
 if(!(uint32_t(p.flags)&gpu_prim::textured)||kind>gpu_prim::kind_rect)return r;
 const int words=p.depth==0?64:(p.depth==1?128:256);
 if(p.base_x+words>1024||p.base_y+256>512){r.rect[r.count++]={0,0,1023,511};return r;}
 r.rect[r.count++]={p.base_x,p.base_y,p.base_x+words-1,p.base_y+255};
 if(p.depth<2){
  const int length=p.depth==0?16:256;
  if(p.pal_x+length>1024)r.rect[r.count++]={0,p.pal_y,1023,p.pal_y};
  else r.rect[r.count++]={p.pal_x,p.pal_y,p.pal_x+length-1,p.pal_y};
 }
 return r;
}
class GpuBatchPlanner{
public:
 static constexpr unsigned max_tracked=48; // primitives tracked per draw call (bounds the O(n) overlap scan)
 explicit GpuBatchPlanner(bool ordered_writes=false):ordered_(ordered_writes){tracked_.reserve(max_tracked);}
 void set_ordered_writes(bool on){ordered_=on;close();}
 bool ordered_writes()const{return ordered_;}
 bool open()const{return open_;}
 // Ends the current draw call: the next primitive starts a new one.
 void close(){tracked_.clear();open_=false;}
 // True when `p` (writing `write`) cannot join the open draw call.
 bool must_split(const BatchRect& write,const GpuPrim& p)const{
  if(!open_||tracked_.size()>=max_tracked)return true;
  const BatchReads reads=batch_reads_of(p);
  for(const Entry& e:tracked_){
   if(!ordered_&&batch_overlap(e.write,write))return true;                                  // WAW
   for(unsigned i=0;i<reads.count;i++)if(batch_overlap(e.write,reads.rect[i]))return true;   // RAW
   for(unsigned i=0;i<e.reads.count;i++)if(batch_overlap(e.reads.rect[i],write))return true; // WAR
  }
  return false;
 }
 // Records `p` in the open draw call, starting a new one first when needed. Returns true when a new draw call was started.
 bool add(const BatchRect& write,const GpuPrim& p){
  const bool start=must_split(write,p);
  if(start){tracked_.clear();open_=true;}
  tracked_.push_back({write,batch_reads_of(p)});
  return start;
 }
private:
 struct Entry{BatchRect write;BatchReads reads;};
 std::vector<Entry> tracked_;
 bool open_=false,ordered_=false;
};
}
