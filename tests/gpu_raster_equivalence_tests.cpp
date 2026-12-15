#include "gpu.hpp"
#include <algorithm>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
using ps1::Gpu;
using Vertex=Gpu::Vertex;
int64_t edge(const Vertex& a,const Vertex& b,const Vertex& p){return int64_t(b.x-a.x)*(p.y-a.y)-int64_t(b.y-a.y)*(p.x-a.x);}
bool inclusive(const Vertex& a,const Vertex& b){return b.y<a.y||(b.y==a.y&&b.x>a.x);}
// Frozen v30.1 reference: recompute all three edge products at every pixel.
void reference_triangle(Gpu& g,Vertex a,Vertex b,Vertex c,uint16_t clut,bool textured,bool raw,bool semi,bool dither){
 int64_t area=edge(a,b,c);if(!area)return;
 if(std::max({a.x,b.x,c.x})-std::min({a.x,b.x,c.x})>=1024||std::max({a.y,b.y,c.y})-std::min({a.y,b.y,c.y})>=512)return;
 if(area<0){std::swap(b,c);area=-area;}
 const int x0=std::max({0,g.left,std::min({a.x,b.x,c.x})}),x1=std::min({1023,g.right,std::max({a.x,b.x,c.x})});
 const int y0=std::max({0,g.top,std::min({a.y,b.y,c.y})}),y1=std::min({511,g.bottom,std::max({a.y,b.y,c.y})});
 const bool flat=(a.color&0xffffff)==(b.color&0xffffff)&&(a.color&0xffffff)==(c.color&0xffffff);
 for(int y=y0;y<=y1;y++)for(int x=x0;x<=x1;x++){
  const Vertex p{x,y,0,0,0};const auto w0=edge(b,c,p),w1=edge(c,a,p),w2=edge(a,b,p);
  if(w0<0||w1<0||w2<0||(w0==0&&!inclusive(b,c))||(w1==0&&!inclusive(c,a))||(w2==0&&!inclusive(a,b)))continue;
  uint32_t color=a.color;
  if(!flat){color=0;for(unsigned shift=0;shift<24;shift+=8)color|=uint32_t((w0*((a.color>>shift)&255)+w1*((b.color>>shift)&255)+w2*((c.color>>shift)&255))/area)<<shift;}
  uint16_t sample=0;
  if(textured){const unsigned u=unsigned((w0*a.u+w1*b.u+w2*c.u)/area),v=unsigned((w0*a.v+w1*b.v+w2*c.v)/area);sample=g.texel(u,v,clut);}
  g.fragment(x,y,color,sample,textured,raw,semi,dither);
 }
}
int main(){try{
 auto ap=std::make_unique<Gpu>(),bp=std::make_unique<Gpu>();auto& a=*ap;auto& b=*bp;
 std::mt19937 rng(0x50533131);unsigned cases=0;std::vector<uint16_t> background(a.vram.size());for(auto& pixel:background)pixel=uint16_t(rng());
 for(unsigned test=0;test<1200;test++){
  a.vram=background;
  a.left=int(rng()%20);a.top=int(rng()%20);a.right=45+int(rng()%40);a.bottom=45+int(rng()%40);
  a.draw_mode=rng()&0x3ff;a.texture_window=rng()&0xfffff;a.force_mask=test&1;a.check_mask=test&2;b=a;
  auto vertex=[&](){return Vertex{int(rng()%140)-30,int(rng()%140)-30,int(rng()%256),int(rng()%256),uint32_t(rng())};};
	 auto v0=vertex(),v1=vertex(),v2=vertex();if(test%3==0)v1.color=v2.color=v0.color;
   if(test%5==0){v1.u=v2.u=v0.u;v1.v=v2.v=v0.v;}
  if(test%17==0)v2=v1;
  const auto clut=uint16_t(rng());const bool tex=test&4,raw=test&8,semi=test&16,dither=test&32;
  a.render_triangle(v0,v1,v2,clut,tex,raw,semi,dither);reference_triangle(b,v0,v1,v2,clut,tex,raw,semi,dither);
  if(a.vram!=b.vram)throw std::runtime_error("incremental raster differs from v30.1 reference at case "+std::to_string(test));
  cases++;
 }
 // Texture feedback: the texture page (or the CLUT) overlaps the pixels being drawn, so pixel n+1 may read what pixel n just wrote.
 // The SIMD path batches eight pixels and must detect this and fall back to strictly sequential order.
 for(unsigned test=0;test<900;test++){
  a.vram=background;a.left=0;a.top=0;a.right=1023;a.bottom=511;a.force_mask=test&1;a.check_mask=test&2;
  const unsigned depth=test%3,feedback_clut=(test/3)%3==2&&depth<2;
  a.texture_window=0;
  const unsigned page_x=feedback_clut?2+rng()%6:rng()%2,page_y=rng()%2; // pages 2.. are clear of columns 0..127
  a.draw_mode=page_x|(page_y<<4)|(depth<<7)|(unsigned(rng()%4)<<5);b=a;
  const int shift=1+int(rng()%9);const unsigned scale=depth==0?4:depth==1?2:1;
  const int y0=int(page_y*256+rng()%40),x0=int(rng()%8);
  const int span=depth==0?48:depth==1?90:120;
  auto vertex=[&](int x,int y){return Vertex{x,y,int(std::clamp((x-shift)*int(scale),0,255)),int(std::clamp(y&255,0,255)),uint32_t(rng())};};
  auto v0=vertex(x0,y0),v1=vertex(x0+span,y0),v2=vertex(x0,y0+20+int(rng()%20));
  if(test%4==0)v1.color=v2.color=v0.color;
  uint16_t clut=uint16_t(rng());
  if(feedback_clut)clut=uint16_t(((y0+int(rng()%10))<<6)|(rng()%4)); // CLUT row inside the drawn rows, columns 0..63
  const bool dither=test&8;
  a.render_triangle(v0,v1,v2,clut,true,false,false,dither);reference_triangle(b,v0,v1,v2,clut,true,false,false,dither);
  if(a.vram!=b.vram)throw std::runtime_error("texture/CLUT feedback differs from sequential reference at case "+std::to_string(test));
  cases++;
 }
 // VRAM->VRAM copy (GP0 80h), CPU->VRAM upload (A0h) and VRAM->CPU read (C0h) against the plain sequential reference.
 for(unsigned test=0;test<600;test++){
  a.vram=background;a.force_mask=test&1;a.check_mask=test&2;b=a;
  const unsigned sx=rng()%1024,sy=rng()%512,dx=(test&4)?(sx+rng()%40)%1024:rng()%1024,dy=(test&4)?(sy+rng()%40)%512:rng()%512;
  const unsigned w=1+rng()%((test&8)?1024:100),h=1+rng()%((test&8)?512:60);
  a.gp0(0x80000000);a.gp0(sx|(sy<<16));a.gp0(dx|(dy<<16));a.gp0((w&1023)|((h&511)<<16));
  const unsigned rw=((w&1023)-1&1023)+1,rh=(((h&511))-1&511)+1;
  for(unsigned y=0;y<rh;y++)for(unsigned x=0;x<rw;x++)b.pixel(((dy+y)&511)*1024+((dx+x)&1023),b.vram[((sy+y)&511)*1024+((sx+x)&1023)]);
  if(a.vram!=b.vram)throw std::runtime_error("VRAM copy differs from sequential reference at case "+std::to_string(test));
  const unsigned ux=rng()%1024,uy=rng()%512,uw=1+rng()%70,uh=1+rng()%40;
  a.gp0(0xa0000000);a.gp0(ux|(uy<<16));a.gp0(uw|(uh<<16));
  std::vector<uint32_t> words((uw*uh+1)/2);for(auto& word:words)word=uint32_t(rng());
  for(auto word:words)a.gp0(word);
  for(unsigned i=0;i<uw*uh;i++)b.pixel(((uy+i/uw)&511)*1024+((ux+i%uw)&1023),uint16_t(words[i/2]>>((i&1)*16)));
  if(a.vram!=b.vram)throw std::runtime_error("VRAM upload differs from reference at case "+std::to_string(test));
  a.gp0(0xc0000000);a.gp0(ux|(uy<<16));a.gp0(uw|(uh<<16));
  for(unsigned i=0;i<uw*uh;i+=2){
   const uint32_t got=a.read_gp0();uint32_t want=b.vram[((uy+i/uw)&511)*1024+((ux+i%uw)&1023)];
   if(i+1<uw*uh)want|=uint32_t(b.vram[((uy+(i+1)/uw)&511)*1024+((ux+(i+1)%uw)&1023)])<<16;
   if(got!=want)throw std::runtime_error("VRAM read differs from reference at case "+std::to_string(test));
  }
  cases++;
 }
 std::cout<<"PASS: "<<cases<<" seeded full-VRAM raster comparisons, winding/degenerate/clipping, flat/Gouraud, texture formats/window, raw/blended/dithered, masks\n";
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
