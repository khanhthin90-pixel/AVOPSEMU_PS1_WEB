#pragma once
#include <algorithm>
#include "disc_image.hpp"
#include "xa_audio.hpp"
#include <array>
#include <cstdint>
#include <deque>
#include <vector>
#include <string>
namespace ps1 {
struct Cdrom {
 DiscImage disc;
 XaAudio xa;
 uint32_t sectors=0,lba=0,last_lba=0,data_lba=0;
 uint64_t sectors_with_fifo_tail=0;
 uint32_t target_lba=0;
 bool setloc_pending=false;
 uint8_t index=0,enable=31,flag=0,mode=0,filter_file=0,filter_channel=0;
 bool busy=false;
 // One tick currently corresponds to one interpreter instruction (approximate CPU clock).
 static constexpr uint32_t command_latency=0xc4e1,init_latency=0x13cce;
 uint32_t response_delay=0,sector_delay=0,irq_delay=0;
 // Minimum source-low interval after ACK; firmware/mechanical completion is still approximate.
 static constexpr uint32_t irq_ack_gap=1000;
 static constexpr uint32_t single_sector_clocks=451584,double_sector_clocks=225792;
 uint32_t sector_interval()const{return (mode&0x80)?double_sector_clocks:single_sector_clocks;}
 // Drive sector storage is independent of the host-facing data FIFO.
 std::vector<uint8_t> sector_buffer;
 bool buffer_valid=false,sector_pending=false;
 void load_data_fifo();
 // Number of following tick() calls that only count timers down: no response, IRQ, command, sector fetch or FIFO refill
 // can happen in them (0: the next tick may do more; UINT_MAX: nothing is counting). Mirrors the order in Cdrom::tick():
 // sector_delay/irq_delay decrements, FIFO refill, then early returns on response_delay and on flag/response/irq_delay.
 unsigned quiet_ticks()const{
  if(audio_start_delay||(requested&&sector_pending&&data.empty()))return 0;
  unsigned bound=~0u;
  // A sector the host has not taken yet (sector_pending) stalls the drive at sector_delay==0: nothing happens until an MMIO access, so that state is quiet too.
  if(reading){
   if(sector_delay){if(sector_delay<2)return 0;bound=sector_delay-1;} // the tick that makes it 0 also fetches the sector
   else if(!(flag||!response.empty()||(sector_pending&&requested)))return 0; // otherwise blocked until an MMIO access
  }
  if(response_delay){ // returns early on every tick until it reaches 0; queued events/commands are not looked at
   if(response_delay<2)return 0;
   return response_delay-1<bound?response_delay-1:bound;
  }
  if(flag||!response.empty())return bound; // returns early (event/command queues untouched); irq_delay only counts down
  if(irq_delay){ // returns early until irq_delay (after its decrement) is 0
   if(irq_delay<2)return 0;
   return irq_delay-1<bound?irq_delay-1:bound;
  }
  return (events.empty()&&pending.empty())?bound:0; // otherwise the tick would deliver an event or run a command
 }
 // Precondition n <= quiet_ticks(). irq_delay saturates at 0 (it only gates events, which cannot fire in these ticks).
 void quiet_advance(unsigned n){
  if(reading&&sector_delay)sector_delay-=n;
  if(response_delay)response_delay-=n;
  if(irq_delay)irq_delay-=std::min<uint32_t>(n,irq_delay);
 }
 uint64_t clocks=0;
 bool playing=false,reading=false,requested=false,motor=true,muted=false,header_valid=false;
 std::array<uint8_t,8> last_header{};
 std::array<uint8_t,4> volume{},active_volume{};
 bool xa_muted=false;
 uint8_t sound_coding=0;
 std::array<uint8_t,2352> audio_sector{};
 unsigned audio_position=588,playing_track=0;
 uint32_t audio_start_delay=0;
 uint64_t cdda_frames=0,cdda_sectors=0;
 std::array<int16_t,2> audio_sample();
 // 0=auto from BOOT executable prefix, 1=USA, 2=Europe, 3=Japan, 4=unlicensed.
 unsigned region=0,detected_region=4;
 // Host option: make GetID report a licensed disc even when the mounted image is not a PS1 disc
 // (no SLUS/SLES/SLPS boot name, audio/data CD, homebrew). Region follows the BIOS (1=USA,2=Europe,3=Japan).
 bool force_licensed=false;unsigned forced_region=1;
 std::string boot_name;
 std::deque<uint8_t> params,response,data;
 struct Event{uint8_t irq;std::vector<uint8_t> bytes;};
 struct Pending{uint8_t command;std::deque<uint8_t> params;};
 std::deque<Event> events;
 std::deque<Pending> pending;
 uint64_t commands=0,sectors_read=0;
 uint8_t last_command=0,last_error=0;
 struct Trace {const char* event="";uint8_t value=0,index=0,flag=0,enable=0,status=0;uint64_t clock=0;uint32_t lba=0;unsigned size=0;std::array<uint8_t,16> bytes{};};
 std::array<Trace,64> history{};
 uint64_t transactions=0;
 void record(const char* event,uint8_t value,const std::vector<uint8_t>& bytes={});
 void mount(const std::filesystem::path& path);
 void eject();
 void reset_controller();
 std::vector<uint8_t> sector(uint32_t number);
 uint8_t read(unsigned port);
 void write(unsigned port,uint8_t value);
 void command(uint8_t value);
 void execute(uint8_t value,const std::deque<uint8_t>& parameters);
 void tick();
 void reply(uint8_t irq,std::vector<uint8_t> bytes);
 bool irq()const{return (flag&enable&31)!=0;}
 uint8_t status()const{return sectors?uint8_t((motor?2:0)|(reading?32:0)|(playing?128:0)):0x10;}
 std::vector<uint8_t> read_file(const std::string& path,unsigned limit=4*1024*1024);
 std::string boot_path();
 std::vector<uint8_t> boot_exe();
 unsigned effective_region()const{return region?region:detected_region;}
 // Region reported by GetID. Unlicensed discs only get one when force_licensed is on and a disc is present.
 unsigned id_region()const{const auto r=effective_region();return (r>=1&&r<=3)?r:(force_licensed&&sectors?forced_region:r);}
 static unsigned region_from_bios(const std::vector<uint8_t>& image);
};
}
