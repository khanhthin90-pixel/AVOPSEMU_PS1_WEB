// GP0/GP1 command decoding edge cases from PSX-SPX: NOP mirrors, transfer-command mirrors and N/A GP1 commands.
// Before V74 these threw std::runtime_error and stopped the emulator.
#include "gpu.hpp"
#include <iostream>
#include <stdexcept>
#include <string>
namespace {
void ck(bool ok,const std::string& what){if(!ok)throw std::runtime_error(what);}
uint16_t px(const ps1::Gpu& g,unsigned x,unsigned y){return g.vram[y*1024+x];}
// GP0(A0h-style) upload of a w*h block of known pixels through `opcode`.
void upload(ps1::Gpu& g,unsigned opcode,unsigned x,unsigned y,unsigned w,unsigned h,uint16_t seed){
 g.gp0(opcode<<24);g.gp0(x|(y<<16));g.gp0(w|(h<<16));
 const unsigned total=w*h;
 for(unsigned i=0;i<total;i+=2){
  const uint16_t lo=uint16_t(seed+i),hi=uint16_t(seed+i+1);
  g.gp0(uint32_t(lo)|(uint32_t(i+1<total?hi:0)<<16));
 }
}
}
int main(){
 try{
  { // GP0(03h..1Eh,E0h,E7h..FFh): accepted, no state change, no parameters swallowed
   ps1::Gpu g;
   const unsigned list[]={0x03,0x04,0x0f,0x1e,0xe0,0xe7,0xef,0xf0,0xff};
   for(unsigned op:list){
    const uint32_t status=g.status,mode=g.draw_mode,window=g.texture_window;const int l=g.left,r=g.right,ox=g.offset_x;
    const uint64_t before=g.ignored_commands;
    g.gp0((op<<24)|0x123456);
    ck(g.count==0,"NOP mirror must not start a packet (op "+std::to_string(op)+")");
    ck(g.status==status&&g.draw_mode==mode&&g.texture_window==window&&g.left==l&&g.right==r&&g.offset_x==ox,"NOP mirror changed GPU state");
    ck(g.ignored_commands==before+1,"NOP mirror is counted");
   }
   // the very next real command still decodes: quick fill of 16x1 at (32,5)
   g.gp0(0x02000000|(0x1f<<3));g.gp0(32|(5u<<16));g.gp0(16|(1u<<16));
   ck(px(g,32,5)!=0&&px(g,47,5)!=0&&px(g,48,5)==0,"fill after NOP mirrors");
  }
  { // GP0(00h) and GP0(01h) stay silent (not counted as ignored)
   ps1::Gpu g;g.gp0(0);g.gp0(0x01000000);ck(g.ignored_commands==0&&g.count==0,"GP0(00h/01h) are plain NOPs");
  }
  { // a parameter word that looks like a NOP mirror is data, not a command
   ps1::Gpu g;
   g.gp0(0x02000000|(0x1f<<3));
   g.gp0(0x05000010u);          // Y = 0x0500 & 0x1FF = 256, X = 16: top byte 05h must NOT be taken for GP0(05h)
   g.gp0(16|(1u<<16));
   ck(g.ignored_commands==0,"parameter words are not decoded as commands");
   ck(px(g,16,256)!=0&&px(g,31,256)!=0&&px(g,15,256)==0,"fill parameters taken from the 05h-looking word");
  }
  { // GP0(80h..9Fh), (A0h..BFh), (C0h..DFh): only the top three bits select the transfer
   ps1::Gpu canonical,mirror;
   upload(canonical,0xa0,100,50,6,3,0x0101);upload(mirror,0xbf,100,50,6,3,0x0101);
   for(unsigned i=0;i<18;i++)ck(px(canonical,100+i%6,50+i/6)==px(mirror,100+i%6,50+i/6),"A0h mirror upload");
   ck(px(mirror,100,50)==0x0101,"upload really landed");
   canonical.gp0(0x80000000);canonical.gp0(100|(50u<<16));canonical.gp0(300|(200u<<16));canonical.gp0(6|(3u<<16));
   mirror.gp0(0x9f123456);mirror.gp0(100|(50u<<16));mirror.gp0(300|(200u<<16));mirror.gp0(6|(3u<<16));
   for(unsigned i=0;i<18;i++)ck(px(canonical,300+i%6,200+i/6)==px(mirror,300+i%6,200+i/6)&&px(mirror,300+i%6,200+i/6)==px(mirror,100+i%6,50+i/6),"80h mirror copy");
   canonical.gp0(0xc0000000);canonical.gp0(100|(50u<<16));canonical.gp0(6|(3u<<16));
   mirror.gp0(0xdf000000);mirror.gp0(100|(50u<<16));mirror.gp0(6|(3u<<16));
   ck(canonical.read_remaining()==18&&mirror.read_remaining()==18,"C0h mirror starts a read of 18 pixels"); // read_remaining() counts pixels
   for(unsigned i=0;i<9;i++)ck(canonical.read_gp0()==mirror.read_gp0(),"C0h mirror data");
  }
  { // GP1 commands that are N/A on hardware are ignored; GP1(40h..FFh) mirror GP1(00h..3Fh)
   ps1::Gpu g;
   const unsigned list[]={0x0a,0x0b,0x0c,0x0f,0x20,0x21,0x3f};
   for(unsigned op:list)g.gp1((op<<24)|0x7);
   ck(g.ignored_commands==7,"N/A GP1 commands are counted, not fatal");
   g.gp1(0x43000001);ck(g.status&(1u<<23),"GP1(43h) mirrors GP1(03h): display off");
  }
  std::cout<<"gpu_command_tests passed\n";return 0;
 }catch(const std::exception& e){std::cerr<<"FAILED: "<<e.what()<<'\n';return 1;}
}
