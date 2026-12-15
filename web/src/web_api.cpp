// AVOPSEMU_PS1 web bridge: single-threaded C API for WebAssembly (and for a native test build).
// The emulator core is used unchanged. Pacing, audio buffering and presentation live in the page (public/app.js).
#include "core.hpp"
#include "display.hpp"
#include "host_pad.hpp"
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define AVW extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define AVW extern "C"
#endif
using namespace ps1;
namespace {
struct Session {
 std::unique_ptr<Bus> bus;
 std::unique_ptr<Cpu> cpu;
 HostPad pad;
 std::string bios,disc,error;
 bool running=false,force_licensed=false,fast_run=true;
 std::vector<uint32_t> pixels;
 std::vector<uint8_t> rgba;
 unsigned width=320,height=240;
 uint64_t last_vblank=~0ull;
 std::vector<int16_t> audio;
};
Session& S(){static Session s;return s;}
void fail(Session& s,const std::string& message){s.error=message;s.running=false;}
}
AVW const char* avw_error(){return S().error.c_str();}
AVW int avw_is_running(){return S().running?1:0;}
AVW void avw_set_force_licensed(int on){S().force_licensed=on!=0;if(S().bus)S().bus->cd.force_licensed=on!=0;}
AVW void avw_set_fast_run(int on){S().fast_run=on!=0;if(S().cpu)S().cpu->fast_run_enabled=on!=0;}
// bios: 512 KiB image path in the virtual FS. disc: .cue/.iso path, or "" to boot the BIOS shell without a disc.
AVW int avw_boot(const char* bios,const char* disc){
 Session& s=S();s.error.clear();s.running=false;
 try{
  s.bios=bios?bios:"";s.disc=disc?disc:"";
  s.bus.reset();s.cpu.reset();
  s.bus=std::make_unique<Bus>();s.cpu=std::make_unique<Cpu>(*s.bus);
  s.bus->load_bios(s.bios);s.cpu->reset();
  if(!s.disc.empty()){s.bus->cd.mount(s.disc);boot_disc(*s.bus,*s.cpu,false);} // BIOS route, like src/main.cpp
  s.bus->sio[0].connected=true;s.bus->sio[0].host_input=&s.pad;s.bus->cd.force_licensed=s.force_licensed;
  // Region-free like a modchip: a data disc answers GetID with the BIOS region, otherwise the BIOS stays in its shell.
  if(!s.disc.empty()&&s.bus->cd.disc.tracks.front().mode!=DiscImage::Mode::Audio)s.bus->cd.region=Cdrom::region_from_bios(s.bus->bios);
  s.cpu->fast_run_enabled=s.fast_run;s.cpu->jit_enabled=false; // the x86-64 JIT cannot run in WebAssembly
  s.pad.clear();s.last_vblank=~0ull;s.running=true;return 0;
 }catch(const std::exception& e){fail(s,e.what());return 1;}
 catch(...){fail(s,"Unknown boot failure");return 1;}
}
// Disc swap without reset. CPU, RAM, BIOS and the CD clock keep running; only the media changes.
// With no sectors the core already reports the shell-open status bit (0x10) and rejects media commands.
AVW void avw_eject(){
 Session& s=S();s.disc.clear();if(!s.bus)return;
 auto& cd=s.bus->cd;
 cd.disc=DiscImage{};cd.sectors=0;cd.boot_name.clear();
 cd.reading=cd.playing=cd.requested=cd.header_valid=cd.setloc_pending=false;
 cd.buffer_valid=cd.sector_pending=false;cd.sector_delay=0;cd.sector_buffer.clear();cd.data.clear();
 cd.lba=cd.last_lba=cd.target_lba=0;
}
AVW int avw_insert(const char* disc){
 Session& s=S();s.error.clear();if(!s.bus||!disc||!*disc){s.error="No running machine or no disc";return 1;}
 try{
  DiscImage next;next.open(disc);
  avw_eject();
  auto& cd=s.bus->cd;cd.disc=std::move(next);cd.sectors=cd.disc.sectors;cd.motor=true;s.disc=disc;
  if(cd.disc.tracks.front().mode!=DiscImage::Mode::Audio)cd.region=Cdrom::region_from_bios(s.bus->bios);
  return 0;
 }catch(const std::exception& e){s.error=e.what();return 1;} // a bad image leaves the tray as it was
}
AVW int avw_reset(){Session& s=S();return avw_boot(s.bios.c_str(),s.disc.c_str());}
// Runs until the emulated machine clock advanced by target_clocks (33868800 per second) or max_wall_ms of host time passed.
// Returns the clocks actually executed. Same pacing basis as Runner(device_clock=true).
AVW double avw_run(double target_clocks,double max_wall_ms){
 Session& s=S();if(!s.running||!s.cpu)return 0;
 using Clock=std::chrono::steady_clock;const auto begin=Clock::now();
 const uint64_t start=s.bus->cd.clocks,goal=start+uint64_t(target_clocks<0?0:target_clocks);
 try{
  unsigned batches=0;
  while(s.bus->cd.clocks<goal){
   s.cpu->run(2048);
   if(s.cpu->bios_system_error){fail(s,s.cpu->failure_summary());break;}
   if((++batches&15)==0&&std::chrono::duration<double,std::milli>(Clock::now()-begin).count()>=max_wall_ms)break;
  }
 }catch(const std::exception& e){fail(s,e.what());}
 catch(...){fail(s,"Unknown emulation failure");}
 return double(s.bus->cd.clocks-start);
}
// Returns 1 when a new video frame (VBlank) was converted. Pixels are RGBA8, row-major, avw_video_width() x avw_video_height().
AVW int avw_video_update(int force){
 Session& s=S();if(!s.bus)return 0;
 const uint64_t vb=s.bus->gpu.vblank_events;
 if(!force&&vb==s.last_vblank)return 0;
 s.last_vblank=vb;
 const DisplayView v=display_view(s.bus->gpu);
 s.width=std::min(1024u,std::max(1u,v.width));s.height=std::min(512u,std::max(1u,v.height));
 DisplayView clipped=v;clipped.width=s.width;clipped.height=s.height;
 s.pixels.resize(size_t(s.width)*s.height); // display_pixels writes every pixel, no clear needed
 display_pixels(s.bus->gpu,clipped,s.pixels.data());
 s.rgba.resize(s.pixels.size()*4);
 // 0x00RRGGBB -> bytes R,G,B,A (little-endian): one 32-bit store per pixel.
 for(size_t i=0;i<s.pixels.size();i++){const uint32_t p=s.pixels[i],c=0xff000000u|((p&0xffu)<<16)|(p&0xff00u)|((p>>16)&0xffu);std::memcpy(&s.rgba[i*4],&c,4);}
 return 1;
}
AVW const uint8_t* avw_video_data(){return S().rgba.data();}
AVW unsigned avw_video_width(){return S().width;}
AVW unsigned avw_video_height(){return S().height;}
// Moves every stereo frame produced by the SPU since the last call into a flat int16 buffer; returns the frame count.
AVW unsigned avw_audio_pull(){
 Session& s=S();s.audio.clear();if(!s.bus)return 0;
 auto& q=s.bus->spu.audio;s.audio.assign(q.begin(),q.end());q.clear();return unsigned(s.audio.size()/2);
}
AVW const int16_t* avw_audio_data(){return S().audio.data();}
// Active-low PS1 button mask (bit n clear = pressed): Select,L3,R3,Start,Up,Right,Down,Left,L2,R2,L1,R1,Triangle,Circle,Cross,Square.
AVW void avw_set_pad(unsigned active_low){S().pad.publish(uint16_t(active_low));}
AVW double avw_clocks(){return S().bus?double(S().bus->cd.clocks):0;}
AVW double avw_instructions(){return S().cpu?double(S().cpu->instructions):0;}
AVW double avw_vblanks(){return S().bus?double(S().bus->gpu.vblank_events):0;}
AVW double avw_spu_generated(){return S().bus?double(S().bus->spu.generated_frames):0;}
AVW double avw_spu_dropped(){return S().bus?double(S().bus->spu.dropped_frames):0;}
AVW unsigned avw_spu_voices(){return S().bus?S().bus->spu.active_voices():0;}
AVW unsigned avw_pc(){return S().cpu?S().cpu->pc:0;}
