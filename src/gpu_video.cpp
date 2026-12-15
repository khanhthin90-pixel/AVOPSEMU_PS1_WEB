#include "gpu.hpp"
#include <algorithm>
namespace ps1 {
void Gpu::update_video_status(){
 const unsigned total=(display[3]&8)?314:263;
 const unsigned start=(vertical_range_set||display[2])?std::min(display[2]&1023,total):16;
 const unsigned end=(vertical_range_set||display[2])?std::min((display[2]>>10)&1023,total):256;
 video_vblank=end<=start||video_line<start||video_line>=end;
 const bool interlaced=display[3]&32;
 // GPUSTAT.13 is the field indicator, always 1 without interlace.
 const bool field_indicator=!interlaced||!video_field;
 // 480i changes line parity per field; 240-line modes change it per scanline.
 const bool odd=!video_vblank&&(((display[3]&36)==36)?video_field:bool(video_line&1));
 status=(status&~0x80002000u)|(field_indicator?0x2000u:0)|(odd?0x80000000u:0);
}
void Gpu::update_hblank_range(){
 const unsigned clocks=(display[3]&8)?3406:3413;
 if(horizontal_range_set||display[1]){
  hblank_start=std::min(display[1]&4095,clocks);
  hblank_end=std::min((display[1]>>12)&4095,clocks);
 }else{
  hblank_start=608;
  hblank_end=3168;
 }
}
unsigned Gpu::video_quiet_ticks(unsigned timer_sources)const{
 if(timer_sources&1)return 0;
 const unsigned clocks=(display[3]&8)?3406:3413;
 if(video_dot>=clocks)return 0;
 unsigned limit=clocks;
 if(timer_sources&2){
  const bool blank=hblank_end<=hblank_start||video_dot<hblank_start||video_dot>=hblank_end;
  if(blank!=video_hblank)return 0;
  limit=std::min(clocks,video_dot<hblank_start?hblank_start:(video_dot<hblank_end?hblank_end:clocks));
  if(limit<=video_dot)return 0;
 }
 const unsigned room=7*(limit-video_dot);
 if(room<=video_fraction)return 0;
 return (room-video_fraction-1)/11;
}
void Gpu::video_advance_quiet(unsigned ticks){
 video_fraction+=11*ticks;video_dot+=video_fraction/7;video_fraction%=7;
 timer_dots=0;timer_hblank_rise=false;
}
// Timing per psx-spx "GPU Timings": video clock = CPU clock * 11/7; 3413 (NTSC) / 3406 (PAL)
// video clocks per line, 263 / 314 lines; dotclock = video clock / 10, 8, 7, 5 or 4.
bool Gpu::tick_video_event(unsigned timer_sources,unsigned elapsed){
 const bool pal=display[3]&8;
 const unsigned clocks=pal?3406u:3413u;
 const bool was_hblank=video_hblank,was_vblank=video_vblank;
 if(timer_sources&1){
  static constexpr unsigned dividers[]={10,8,5,4};
  const unsigned divider=(display[3]&64)?7:dividers[display[3]&3];
  pixel_fraction+=elapsed;
  // At most a few iterations, even right after a resolution change.
  while(pixel_fraction>=divider){pixel_fraction-=divider;timer_dots++;}
 }
 if(video_dot>=clocks){
  video_dot-=clocks;pixel_fraction=0;
  if(++video_line>=(pal?314u:263u)){video_line=0;video_frames++;video_field=!video_field;}
  update_video_status();
 }
 if(timer_sources&2){
  video_hblank=hblank_end<=hblank_start||video_dot<hblank_start||video_dot>=hblank_end;
  timer_hblank_rise=!was_hblank&&video_hblank;
 }
 const bool entered_blank=!was_vblank&&video_vblank;
 if(entered_blank){vblank_events++;if(backend)backend->flush();if(vblank_observer)vblank_observer(vblank_observer_user,*this);}
 return entered_blank;
}
}
