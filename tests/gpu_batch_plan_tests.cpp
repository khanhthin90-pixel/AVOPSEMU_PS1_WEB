// Draw-call batching rules of the Direct3D 11 GPU backend (src/gpu_batch_plan.hpp), verified without a GPU.
//
// Model: inside one draw call the GPU may run pixel invocations in ANY order, except that with Rasterizer Ordered Views (ROV)
// invocations of the SAME pixel keep primitive order. The planner must therefore only put primitives in one draw call when the
// result cannot depend on that order. The test runs the very shader core the backend compiles (src/gpu_raster_core.hpp, as C++)
// on random primitive streams two ways and compares the whole VRAM:
//   reference : primitives strictly in order, pixel by pixel (PS1 semantics, what the CPU rasterizer does)
//   scheduled : the planner's draw calls, each executed with an adversarial pixel order (reversed, shuffled, pixel-major)
// A correct planner gives identical VRAM. The same test is run against the V73 batching rule and a planner with one hazard
// removed; both must be caught, which proves the test can see the bugs it guards against.
#include "gpu_batch_plan.hpp"
#include "hlsl_shim.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
using Prim=ps1::GpuPrim;
namespace {
RWTexture2D<uint> vram;
Texture2D<uint> source;
#define AVOPS_SHADER_AS_CPP
#include "gpu_raster_core.hpp"
void ck(bool ok,const std::string& what){if(!ok)throw std::runtime_error(what);}
using ps1::BatchRect;
using namespace ps1::gpu_prim;

BatchRect write_rect(const Prim& p){return {p.x0,p.y0,p.x1,p.y1};}
Prim rect_prim(int x,int y,int w,int h,uint32_t flags){
 Prim p;p.x0=x;p.y0=y;p.x1=x+w-1;p.y1=y+h-1;p.ax=x;p.ay=y;p.bu=1;p.bv=1;p.ca=0x405060;
 p.flags=int32_t(flags|(kind_rect<<kind_shift));return p;
}
void texture(Prim& p,int base_x,int base_y,int depth,int pal_x,int pal_y){p.base_x=base_x;p.base_y=base_y;p.depth=depth;p.pal_x=pal_x;p.pal_y=pal_y;}

// ---- planners under test ----------------------------------------------------------------------------------------------
// Runs a planner over a primitive stream and returns the start index of every draw call.
template<class Planner> std::vector<std::size_t> plan(const std::vector<Prim>& prims,Planner& planner){
 std::vector<std::size_t> starts;
 for(std::size_t i=0;i<prims.size();i++)if(planner.add(write_rect(prims[i]),prims[i]))starts.push_back(i);
 return starts;
}
// The batching rule of V73, kept verbatim as a reference: write/write and read-after-write only, no write-after-read.
struct LegacyV73{
 std::vector<BatchRect> group;bool open=false;
 bool add(const BatchRect& w,const Prim& p){
  bool conflict=!open||group.size()>=48;
  if(!conflict){
   const ps1::BatchReads reads=ps1::batch_reads_of(p);
   for(const BatchRect& g:group){
    if(ps1::batch_overlap(g,w)){conflict=true;break;}
    for(unsigned i=0;i<reads.count;i++)if(ps1::batch_overlap(g,reads.rect[i])){conflict=true;break;}
    if(conflict)break;
   }
  }
  if(conflict){group.clear();open=true;}
  group.push_back(w);return conflict;
 }
};
// A planner with the read-after-write check removed (must be caught).
struct NoRaw{
 std::vector<BatchRect> group;bool open=false;
 bool add(const BatchRect& w,const Prim&){
  bool conflict=!open||group.size()>=48;
  for(const BatchRect& g:group)if(ps1::batch_overlap(g,w))conflict=true;
  if(conflict){group.clear();open=true;}
  group.push_back(w);return conflict;
 }
};

// ---- execution --------------------------------------------------------------------------------------------------------
struct Item{int prim;int x,y;};
std::vector<Item> items_of(const std::vector<Prim>& prims,std::size_t begin,std::size_t end){
 std::vector<Item> items;
 for(std::size_t i=begin;i<end;i++)for(int y=prims[i].y0;y<=prims[i].y1;y++)for(int x=prims[i].x0;x<=prims[i].x1;x++)items.push_back({int(i),x,y});
 return items;
}
void execute(const std::vector<Prim>& prims,const std::vector<Item>& items,std::vector<uint>& mem){
 vram.data=&mem;
 for(const Item& it:items)shade_prim(prims[std::size_t(it.prim)],it.x,it.y);
}
std::vector<uint> run_reference(const std::vector<Prim>& prims,const std::vector<uint>& start){
 std::vector<uint> mem=start;
 execute(prims,items_of(prims,0,prims.size()),mem);
 return mem;
}
uint32_t pixel_hash(int x,int y,uint32_t salt){
 uint32_t h=uint32_t(x)*0x9e3779b1u^uint32_t(y)*0x85ebca6bu^salt*0xc2b2ae35u;
 h^=h>>15;h*=0x2c1b3c6du;h^=h>>12;h*=0x297a2d39u;h^=h>>15;return h;
}
bool pixel_less(const Item& a,const Item& b,uint32_t salt){
 const uint32_t ha=pixel_hash(a.x,a.y,salt),hb=pixel_hash(b.x,b.y,salt);
 if(ha!=hb)return ha<hb;
 if(a.y!=b.y)return a.y<b.y;
 if(a.x!=b.x)return a.x<b.x;
 return false;
}
// Executes each draw call in an order the hardware is allowed to choose.
//  without ROV: any order at all;
//  with ROV   : any order of different pixels, but the invocations of one pixel stay in primitive order.
std::vector<uint> run_scheduled(const std::vector<Prim>& prims,const std::vector<std::size_t>& starts,const std::vector<uint>& start,
                                bool ordered_writes,std::mt19937& rng){
 std::vector<uint> mem=start;
 for(std::size_t g=0;g<starts.size();g++){
  const std::size_t begin=starts[g],end=g+1<starts.size()?starts[g+1]:prims.size();
  std::vector<Item> items=items_of(prims,begin,end);
  const uint32_t salt=uint32_t(rng());
  const unsigned schedule=rng()%4;
  if(!ordered_writes){
   if(schedule==0) // newest primitive first, bottom-right to top-left
    std::stable_sort(items.begin(),items.end(),[](const Item& a,const Item& b){if(a.prim!=b.prim)return a.prim>b.prim;if(a.y!=b.y)return a.y>b.y;return a.x>b.x;});
   else if(schedule==1){std::shuffle(items.begin(),items.end(),rng);}
   else if(schedule==2){std::shuffle(items.begin(),items.end(),rng);std::reverse(items.begin(),items.end());}
   else std::stable_sort(items.begin(),items.end(),[&](const Item& a,const Item& b){return pixel_less(a,b,salt);});
  }else{
   // Every ROV-legal schedule sorts by pixel (in some order) and keeps primitive order inside a pixel.
   if(schedule==0) // pixel-major, bottom-right to top-left
    std::stable_sort(items.begin(),items.end(),[](const Item& a,const Item& b){if(a.y!=b.y)return a.y>b.y;if(a.x!=b.x)return a.x>b.x;return a.prim<b.prim;});
   else if(schedule==1) // pixel-major, hashed pixel order
    std::stable_sort(items.begin(),items.end(),[&](const Item& a,const Item& b){if(pixel_less(a,b,salt))return true;if(pixel_less(b,a,salt))return false;return a.prim<b.prim;});
   else{ // shuffled, then the per-pixel order restored by a stable sort on primitive within an unchanged pixel permutation
    std::shuffle(items.begin(),items.end(),rng);
    std::vector<std::size_t> position(items.size());
    // visit pixels in shuffled order of first appearance; inside a pixel by primitive
    std::vector<Item> ordered;ordered.reserve(items.size());
    std::vector<char> done(items.size(),0);
    for(std::size_t i=0;i<items.size();i++){
     if(done[i])continue;
     std::vector<Item> same;
     for(std::size_t j=i;j<items.size();j++)if(!done[j]&&items[j].x==items[i].x&&items[j].y==items[i].y){same.push_back(items[j]);done[j]=1;}
     std::sort(same.begin(),same.end(),[](const Item& a,const Item& b){return a.prim<b.prim;});
     ordered.insert(ordered.end(),same.begin(),same.end());
    }
    items.swap(ordered);
   }
  }
  execute(prims,items,mem);
 }
 return mem;
}

// ---- random streams ---------------------------------------------------------------------------------------------------
// Everything happens in a small hot area so that writes, texture pages and CLUT rows collide often.
// A primitive that samples the area it is drawing into depends on the pixel order inside ONE primitive, which no batching rule can
// fix (the CPU rasterizer is row-major, the GPU is unordered). The backend does not handle it; the stream generator avoids it.
bool samples_own_target(const Prim& p){
 const ps1::BatchReads reads=ps1::batch_reads_of(p);
 for(unsigned i=0;i<reads.count;i++)if(ps1::batch_overlap(write_rect(p),reads.rect[i]))return true;
 return false;
}
Prim random_prim_raw(std::mt19937& rng){
 auto r=[&](unsigned n){return int(rng()%n);};
 Prim p;
 const int w=2+r(26),h=2+r(26),x=r(300),y=r(100);
 uint32_t flags=0;
 if(r(2))flags|=textured;
 if(r(4)==0)flags|=raw;
 if(r(3)==0)flags|=semi|(uint32_t(r(4))<<blend_shift);
 if(r(4)==0)flags|=check_mask;
 if(r(4)==0)flags|=force_mask;
 const bool tri=r(3)==0;
 if(!tri){
  p=rect_prim(x,y,w,h,flags);p.bu=r(2)?1:-1;p.bv=r(2)?1:-1;p.au=r(256);p.av=r(256);
 }else{
  if(r(2))flags|=dither;
  p.x0=x;p.y0=y;p.x1=x+w-1;p.y1=y+h-1;
  p.ax=x;p.ay=y;p.bx=x+w;p.by=y;p.cx=x;p.cy=y+h;p.area=w*h;
  p.au=r(256);p.av=r(256);p.bu=r(256);p.bv=r(256);p.cu=r(256);p.cv=r(256);
  p.ca=r(0x1000000);p.cb=r(0x1000000);p.cc=r(0x1000000);
  if(!(flags&textured)&&r(2)){flags|=flat;p.cb=p.cc=p.ca;}
  p.flags=int32_t(flags|(kind_triangle<<kind_shift));
 }
 if(flags&textured){
  texture(p,r(16)*64,r(10)<7?0:256,r(4),r(64)*16,r(10)<7?r(100):r(512));
  p.mx=r(32)*8;p.my=r(32)*8;p.wx=(r(32)*8)&p.mx;p.wy=(r(32)*8)&p.my;
 }
 return p;
}
Prim random_prim(std::mt19937& rng){
 for(;;){const Prim p=random_prim_raw(rng);if(!samples_own_target(p))return p;}
}
std::vector<uint> random_vram(std::mt19937& rng){
 std::vector<uint> mem(1024*512);
 for(uint& v:mem)v=uint(rng())&0xffffu;
 return mem;
}
}

int main(int argc,char** argv){
 try{
  // ---- unit cases ----------------------------------------------------------------------------------------------------
  const uint32_t tex=textured;
  { // disjoint primitives share one draw call in both modes
   for(int ordered=0;ordered<2;ordered++){
    ps1::GpuBatchPlanner pl(ordered);
    Prim a=rect_prim(0,0,16,16,0),b=rect_prim(100,0,16,16,0);
    ck(pl.add(write_rect(a),a),"first primitive opens a draw call");
    ck(!pl.add(write_rect(b),b),"disjoint primitives share a draw call");
   }
  }
  { // write-after-write: split without ROV, one draw call with ROV
   Prim a=rect_prim(0,0,16,16,0),b=rect_prim(8,8,16,16,0);
   ps1::GpuBatchPlanner plain(false),rov(true);
   plain.add(write_rect(a),a);rov.add(write_rect(a),a);
   ck(plain.add(write_rect(b),b),"overlapping writes split without ROV");
   ck(!rov.add(write_rect(b),b),"overlapping writes batch with ROV");
  }
  { // read-after-write: a texture page that was just drawn into always splits, ROV or not
   Prim a=rect_prim(0,0,64,64,0);
   Prim b=rect_prim(300,0,8,8,tex);texture(b,0,0,2,0,0);
   for(int ordered=0;ordered<2;ordered++){
    ps1::GpuBatchPlanner pl(ordered);pl.add(write_rect(a),a);
    ck(pl.add(write_rect(b),b),"reading an area written earlier in the batch must split");
   }
  }
  { // write-after-read (missing in V73): drawing into the page an earlier primitive samples always splits
   Prim a=rect_prim(300,0,8,8,tex);texture(a,0,0,2,0,500);
   Prim b=rect_prim(10,10,16,16,0);
   for(int ordered=0;ordered<2;ordered++){
    ps1::GpuBatchPlanner pl(ordered);pl.add(write_rect(a),a);
    ck(pl.add(write_rect(b),b),"writing an area sampled earlier in the batch must split");
    LegacyV73 old;old.add(write_rect(a),a);
    ck(!old.add(write_rect(b),b),"the V73 rule did not catch write-after-read (documents the fixed bug)");
   }
  }
  { // CLUT row is a read too
   Prim a=rect_prim(300,0,8,8,tex);texture(a,640,0,0,32,40);   // 4-bit: page x 640..703, CLUT = x 32..47, row 40
   Prim b=rect_prim(40,40,4,1,0);
   ps1::GpuBatchPlanner pl(true);pl.add(write_rect(a),a);
   ck(pl.add(write_rect(b),b),"writing the CLUT row of an earlier primitive must split");
  }
  { // a wrapping texture page counts as reading the whole VRAM
   Prim a=rect_prim(300,0,8,8,tex);texture(a,960,0,2,0,500);
   Prim b=rect_prim(700,300,4,4,0);
   ps1::GpuBatchPlanner pl(true);pl.add(write_rect(a),a);
   ck(pl.add(write_rect(b),b),"wrapping texture page reads everything");
  }
  { // tracking limit
   ps1::GpuBatchPlanner pl(true);unsigned splits=0;
   for(int i=0;i<49;i++){Prim p=rect_prim(i*20,0,4,4,0);if(pl.add(write_rect(p),p))splits++;}
   ck(splits==2,"48 primitives per draw call, then a new one");
  }
  { // closing ends the draw call
   ps1::GpuBatchPlanner pl(true);Prim a=rect_prim(0,0,4,4,0),b=rect_prim(50,0,4,4,0);
   pl.add(write_rect(a),a);pl.close();ck(pl.add(write_rect(b),b),"close() starts a new draw call");
  }

  // ---- property test with adversarial scheduling ---------------------------------------------------------------------
  const unsigned seed=argc>1?unsigned(std::strtoul(argv[1],nullptr,0)):0xB47C4u; // optional: seed, number of streams
  std::mt19937 rng(seed);
  const int streams=argc>2?std::atoi(argv[2]):160,length=70;
  unsigned plain_bad=0,rov_bad=0,legacy_bad=0,noraw_bad=0,groups_plain=0,groups_rov=0,total_prims=0;
  for(int s=0;s<streams;s++){
   std::vector<Prim> prims;for(int i=0;i<length;i++)prims.push_back(random_prim(rng));
   const std::vector<uint> start=random_vram(rng);
   const std::vector<uint> expected=run_reference(prims,start);
   ps1::GpuBatchPlanner plain(false),rov(true);LegacyV73 legacy;NoRaw noraw;
   const auto starts_plain=plan(prims,plain),starts_rov=plan(prims,rov),starts_legacy=plan(prims,legacy),starts_noraw=plan(prims,noraw);
   groups_plain+=unsigned(starts_plain.size());groups_rov+=unsigned(starts_rov.size());total_prims+=unsigned(prims.size());
   ck(starts_rov.size()<=starts_plain.size(),"ROV batching never needs more draw calls than the plain rule");
   if(run_scheduled(prims,starts_plain,start,false,rng)!=expected)plain_bad++;
   if(run_scheduled(prims,starts_rov,start,true,rng)!=expected)rov_bad++;
   if(run_scheduled(prims,starts_legacy,start,false,rng)!=expected)legacy_bad++;
   if(run_scheduled(prims,starts_noraw,start,false,rng)!=expected)noraw_bad++;
  }
  std::cout<<"streams="<<streams<<" primitives="<<total_prims<<" draw calls: plain="<<groups_plain<<" rov="<<groups_rov
           <<" | mismatching streams: plain="<<plain_bad<<" rov="<<rov_bad<<" V73-rule="<<legacy_bad<<" no-RAW-mutant="<<noraw_bad<<'\n';
  ck(plain_bad==0,"plain batching reproduced the sequential VRAM under adversarial scheduling");
  ck(rov_bad==0,"ROV batching reproduced the sequential VRAM under adversarial scheduling");
  ck(legacy_bad>0,"test sensitivity: the V73 rule (no write-after-read check) must be caught");
  ck(noraw_bad>0,"test sensitivity: a planner without read-after-write must be caught");
  ck(groups_rov<groups_plain,"ROV batching must reduce draw calls on overlapping workloads");
  std::cout<<"gpu_batch_plan_tests passed\n";
  return 0;
 }catch(const std::exception& e){std::cerr<<"FAILED: "<<e.what()<<'\n';return 1;}
}
