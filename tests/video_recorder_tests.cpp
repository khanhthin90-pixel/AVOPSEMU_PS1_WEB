// Tests for the headless MP4 recorder (src/video_recorder.*). Linux only. Exit 77 = skipped (no ffmpeg with libx264).
// usage: video_recorder_tests path/to/exe.exe
#include "core.hpp"
#include "display.hpp"
#include "video_recorder.hpp"
#include <cstdio>
#include <functional>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <unistd.h>
using namespace ps1;
namespace fs=std::filesystem;
static int failures=0;
#define CHECK(cond) do{if(!(cond)){std::cerr<<"FAIL "<<__FILE__<<":"<<__LINE__<<": "<<#cond<<"\n";++failures;}}while(0)
static std::string shell(const std::string& command){
 std::string out;FILE* pipe=popen(command.c_str(),"r");if(!pipe)return out;
 char buf[65536];size_t n;while((n=fread(buf,1,sizeof buf,pipe))>0)out.append(buf,n);pclose(pipe);return out;
}
struct Machine{
 Bus bus;Cpu cpu;
 explicit Machine(const std::string& exe):cpu(bus){
  std::ifstream file(exe,std::ios::binary);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)),{});
  if(bytes.empty()){std::cerr<<"cannot read "<<exe<<"\n";std::exit(2);}
  load_exe(bus,cpu,bytes);bus.sio[0].connected=true;
 }
 void run(uint64_t steps){uint64_t done=0;while(done<steps)done+=cpu.run(std::min<uint64_t>(steps-done,1u<<22));}
};
// The diagnostic prints one wall-clock line ("GPU host rasterizer time ns=..."), documented as host CPU time and not machine
// state; every other line must match exactly.
static std::string machine_state(const Cpu& cpu){
 std::istringstream in(cpu.diagnostic());std::string line,out;
 while(std::getline(in,line))if(line.find("host rasterizer time")==std::string::npos)out+=line+"\n";
 return out;
}
static std::string expect_throw(const std::function<void()>& f){
 try{f();}catch(const std::runtime_error& e){return e.what();}
 return "<no exception>";
}
static std::string write_fake_ffmpeg(const fs::path& path,bool with_h264,const std::string& body){
 std::ofstream out(path);
 out<<"#!/bin/sh\ncase \"$*\" in\n *-version*) echo 'ffmpeg version fake'; exit 0;;\n *-encoders*) echo ' V....D "<<(with_h264?"libx264":"other")<<"  fake'; exit 0;;\nesac\n"<<body<<"\n";
 out.close();fs::permissions(path,fs::perms::owner_all);return path.string();
}
int main(int argc,char** argv){
 if(argc<2){std::cerr<<"usage: video_recorder_tests exe\n";return 2;}
 const std::string exe=argv[1];
 const fs::path dir=fs::temp_directory_path()/("ps1_video_test_"+std::to_string(getpid()));fs::create_directories(dir);
 {
  Machine m(exe);
  VideoOptions o;o.path=(dir/"x.mp4").string();
  o.fps=0;CHECK(expect_throw([&]{VideoRecorder r(m.bus,m.bus.gpu,o);}).find("--video-fps")!=std::string::npos);
  o.fps=60;o.scale=9;CHECK(expect_throw([&]{VideoRecorder r(m.bus,m.bus.gpu,o);}).find("--video-scale")!=std::string::npos);
  o.scale=1;o.codec="nope";CHECK(expect_throw([&]{VideoRecorder r(m.bus,m.bus.gpu,o);}).find("--video-codec")!=std::string::npos);
  o.codec="h264";o.ffmpeg=(dir/"does-not-exist").string();CHECK(expect_throw([&]{VideoRecorder r(m.bus,m.bus.gpu,o);}).find("Cannot run")!=std::string::npos);
  o.ffmpeg=write_fake_ffmpeg(dir/"noenc.sh",false,"exit 0");
  const auto msg=expect_throw([&]{VideoRecorder r(m.bus,m.bus.gpu,o);});
  CHECK(msg.find("no 'libx264' encoder")!=std::string::npos);
  CHECK(m.bus.gpu.vblank_observer==nullptr); // a failed constructor never leaves an observer behind
  o.ffmpeg="ffmpeg";o.path=(dir/"missing-dir"/"x.mp4").string();CHECK(expect_throw([&]{VideoRecorder r(m.bus,m.bus.gpu,o);}).find("directory does not exist")!=std::string::npos);
 }
 // Encoder that dies immediately: must become a clear error, never a SIGPIPE crash or a hang.
 {
  Machine m(exe);VideoOptions o;o.path=(dir/"dead.mp4").string();o.ffmpeg=write_fake_ffmpeg(dir/"dead.sh",true,"exit 7");
  auto r=std::make_unique<VideoRecorder>(m.bus,m.bus.gpu,o);
  m.run(40000000);
  const auto msg=expect_throw([&]{r->finish();});
  CHECK(msg.find("ffmpeg")!=std::string::npos);CHECK(r->failed());CHECK(m.bus.gpu.vblank_observer==nullptr);
 }
 // Slow encoder: backpressure, every VBlank frame accounted for, none dropped.
 {
  Machine m(exe);VideoOptions o;o.path=(dir/"slow.mp4").string();o.queue_frames=2;o.ffmpeg=write_fake_ffmpeg(dir/"slow.sh",true,"sleep 1; cat >/dev/null");
  const auto start_events=m.bus.gpu.vblank_events;
  VideoRecorder r(m.bus,m.bus.gpu,o);
  m.run(40000000);r.finish();const auto s=r.stats();
  CHECK(s.vblanks==m.bus.gpu.vblank_events-start_events);CHECK(s.vblanks>10);
  CHECK(s.frames_captured+s.skipped==s.vblanks);CHECK(s.frames_written==s.frames_captured+s.repeated);
  CHECK(s.backpressure_stalls>0);CHECK(s.stall_seconds>0.0);CHECK(s.max_queue_depth<=2);CHECK(s.encoder_exit==0);
 }
 // Real FFmpeg: skip when libx264 is missing.
 const bool have_x264=shell("ffmpeg -hide_banner -encoders 2>/dev/null").find(" libx264 ")!=std::string::npos;
 if(!have_x264){std::cerr<<"SKIP real encode: ffmpeg/libx264 not available\n";fs::remove_all(dir);return failures?1:77;}
 const uint64_t steps=40000000;
 // Reference run without video.
 Machine ref(exe);ref.run(steps);
 for(unsigned fps:{60u,30u,120u}){
  Machine m(exe);VideoOptions o;o.path=(dir/("t"+std::to_string(fps)+".mp4")).string();o.fps=fps;
  const auto start_events=m.bus.gpu.vblank_events;
  {
   VideoRecorder r(m.bus,m.bus.gpu,o);
   m.run(steps);r.finish();const auto s=r.stats();
   CHECK(s.vblanks==m.bus.gpu.vblank_events-start_events);CHECK(s.frames_captured+s.skipped==s.vblanks);CHECK(s.frames_written==s.frames_captured+s.repeated);
   if(fps==60)CHECK(s.skipped==0);               // 60 fps >= VBlank rate (~59.3): nothing is skipped
   if(fps==30)CHECK(s.repeated==0&&s.skipped>0); // 30 fps < VBlank rate: skips only
   if(fps==120)CHECK(s.repeated>0&&s.skipped==0);
   const std::string probe=shell("ffprobe -v error -count_frames -select_streams v:0 -show_entries stream=codec_name,width,height,avg_frame_rate,nb_read_frames,pix_fmt -of default=nw=1 '"+o.path+"'");
   std::ostringstream want;want<<"nb_read_frames="<<s.frames_written;
   CHECK(probe.find("codec_name=h264")!=std::string::npos);CHECK(probe.find("width=640")!=std::string::npos);CHECK(probe.find("height=480")!=std::string::npos);
   CHECK(probe.find("avg_frame_rate="+std::to_string(fps)+"/1")!=std::string::npos);CHECK(probe.find(want.str())!=std::string::npos);
   if(probe.find(want.str())==std::string::npos)std::cerr<<probe;
  }
  // Recording must not change the machine at all.
  CHECK(machine_state(m.cpu)==machine_state(ref.cpu));
  CHECK(m.bus.gpu.vram==ref.bus.gpu.vram);CHECK(m.bus.spu.audio==ref.bus.spu.audio);
  CHECK(m.bus.cd.clocks==ref.bus.cd.clocks);CHECK(m.bus.gpu.vblank_events==ref.bus.gpu.vblank_events);CHECK(m.bus.gpu.video_frames==ref.bus.gpu.video_frames);
  CHECK(m.bus.irq0_latch_requests==ref.bus.irq0_latch_requests);CHECK(m.cpu.instructions==ref.cpu.instructions);
 }
 // Pixel check on the 60 fps file: the last decoded frame must match the final framebuffer (the program draws a static scene).
 {
  const auto view=display_view(ref.bus.gpu);std::vector<uint32_t> px(size_t(view.width)*view.height);display_pixels(ref.bus.gpu,view,px.data());
  const std::string raw=shell("ffmpeg -v error -sseof -0.2 -i '"+(dir/"t60.mp4").string()+"' -f rawvideo -pix_fmt rgb24 - | tail -c 921600");
  CHECK(raw.size()==640*480*3);
  if(raw.size()==640*480*3){
   double err=0;uint64_t nonblack=0;
   for(unsigned y=0;y<480;y++)for(unsigned x=0;x<640;x++){
    const uint32_t p=px[size_t(y*view.height/480)*view.width+size_t(x*view.width/640)];const unsigned char* d=reinterpret_cast<const unsigned char*>(raw.data())+(size_t(y)*640+x)*3;
    err+=std::abs(int(p>>16&255)-int(d[0]))+std::abs(int(p>>8&255)-int(d[1]))+std::abs(int(p&255)-int(d[2]));nonblack+=(d[0]|d[1]|d[2])!=0;
   }
   const double mean=err/(640.0*480*3);std::cout<<"last frame mean abs error vs framebuffer: "<<mean<<" nonblack="<<nonblack<<"\n";
   CHECK(mean<2.5);CHECK(nonblack>1000);
  }
 }
 fs::remove_all(dir);
 if(failures){std::cerr<<failures<<" check(s) failed\n";return 1;}
 std::cout<<"video_recorder_tests passed\n";return 0;
}
