#include "core.hpp"
#include "diagnostic_capture.hpp"
#include "video_recorder.hpp"
#include "wav.hpp"
#include <memory>
#include <iostream>
#include <fstream>
#include <iterator>
#include <filesystem>
#include <stdexcept>
#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <limits>
#ifdef _WIN32
#include "win_crash_diagnostics.hpp"
#endif
namespace {
// Ctrl+C or SIGTERM (for example `timeout --signal=INT 600 ps1_lab ...`) ends an unlimited run cleanly:
// the WAV header is finalized, the final capture is saved and --stats is printed.
volatile std::sig_atomic_t stop_requested=0;
extern "C" void on_stop_signal(int){stop_requested=1;}
constexpr uint64_t unlimited_steps=std::numeric_limits<uint64_t>::max();
// Longest batch when no WAV/capture boundary applies. About 20-80 ms of host time, which bounds how late a stop signal is noticed.
constexpr uint64_t max_batch=uint64_t(1)<<22;
}
int main(int argc,char** argv){
#ifdef _WIN32
 ps1::win_diag::install_handlers();
 const bool diagnostics_ready=ps1::win_diag::initialize_default();
 if(!diagnostics_ready)std::cerr<<"Crash diagnostics could not open %LOCALAPPDATA%\\AVOPSEMU\\Logs.\n";
#endif
 try{
  ps1::Bus bus;ps1::Cpu cpu(bus);
  if(argc==1||(argc==2&&std::string(argv[1])=="--demo")){
   ps1::install_demo(bus);cpu.reset(0);for(int i=0;i<4;i++)cpu.step();std::cout<<"MIPS demo: 7 + 5 = "<<bus.read32(256)<<"\n";return 0;
  }
   std::string bios,exe,disc,wav,capture;
   ps1::VideoOptions video;
   bool video_option_used=false;
   auto parse_uint=[](const std::string& name,const std::string& value){
    size_t used=0;unsigned long parsed=0;
    if(value.empty()||value.find_first_not_of("0123456789")!=std::string::npos)throw std::runtime_error(name+" must be a positive integer");
    try{parsed=std::stoul(value,&used);}catch(const std::exception&){throw std::runtime_error(name+" is out of range");}
    if(used!=value.size()||parsed>1000000)throw std::runtime_error(name+" is out of range");
    return static_cast<unsigned>(parsed);
   };
   bool fast_run=true,jit=false,stats=false;
   auto on_off=[](const std::string& name,const std::string& value){
    if(value=="on")return true;
    if(value=="off")return false;
    throw std::runtime_error(name+" must be on or off");
   };
	   uint64_t steps=1000000,capture_interval=0;unsigned cpu_profile_interval=0;
  for(int i=1;i<argc;i++){
   const std::string arg=argv[i];if(i+1>=argc)throw std::runtime_error("Missing option value");
   const std::string value=argv[++i];
	   if(arg=="--bios")bios=value;
	else if(arg=="--exe")exe=value;
	else if(arg=="--disc")disc=value;
	else if(arg=="--wav")wav=value;
	else if(arg=="--capture")capture=value;
	else if(arg=="--video")video.path=value;
	else if(arg=="--video-fps"){video.fps=parse_uint(arg,value);video_option_used=true;}
	else if(arg=="--video-scale"){video.scale=parse_uint(arg,value);video_option_used=true;}
	else if(arg=="--video-codec"){video.codec=value;video_option_used=true;}
	else if(arg=="--video-queue"){video.queue_frames=parse_uint(arg,value);video_option_used=true;}
	else if(arg=="--ffmpeg"){video.ffmpeg=value;video_option_used=true;}
	else if(arg=="--fast-run")fast_run=on_off(arg,value);
	else if(arg=="--jit")jit=on_off(arg,value);
	else if(arg=="--stats")stats=on_off(arg,value);
	else if(arg=="--capture-every-instructions"){size_t used=0;capture_interval=std::stoull(value,&used);if(used!=value.size()||!capture_interval)throw std::runtime_error("Capture interval must be greater than zero");}
	else if(arg=="--cpu-profile-interval"){size_t used=0;const auto interval=std::stoull(value,&used);if(used!=value.size()||interval<ps1::Cpu::minimum_profile_sample_interval||interval>ps1::Cpu::maximum_profile_sample_interval)throw std::runtime_error("CPU profile interval must be from 64 to 65536 instructions");cpu_profile_interval=static_cast<unsigned>(interval);}
	else if(arg=="--steps"){
	 if(value=="unlimited")steps=unlimited_steps;
	 else{
	  if(value.empty()||value.find_first_not_of("0123456789")!=std::string::npos)throw std::runtime_error("Steps must be a number or unlimited");
	  size_t used=0;try{steps=std::stoull(value,&used);}catch(const std::out_of_range&){throw std::runtime_error("Step count is too large");}
	  if(used!=value.size())throw std::runtime_error("Steps must be a number or unlimited");
	 }
	}
   else throw std::runtime_error("Unknown CLI option");
  }
  if((bios.empty()&&exe.empty()&&disc.empty())||(!exe.empty()&&(!bios.empty()||!disc.empty())))throw std::runtime_error("Choose EXE, disc direct boot, or BIOS with optional disc");
  if(!bios.empty()){bus.load_bios(bios);cpu.reset();}
  if(!disc.empty()){bus.cd.mount(disc);ps1::boot_disc(bus,cpu,bios.empty());}
  if(!exe.empty()){
   std::ifstream file(exe,std::ios::binary|std::ios::ate);if(!file||file.tellg()>4*1024*1024)throw std::runtime_error("EXE unavailable or exceeds 4 MiB");
   file.seekg(0);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)),{});ps1::load_exe(bus,cpu,bytes);
  }
  bus.sio[0].connected=true;
	if(cpu_profile_interval){
	 ps1::CpuDebugOptions profile;profile.profiler_enabled=true;profile.profile_sample_interval=cpu_profile_interval;std::string error;
	 if(!cpu.configure_debug(profile,error))throw std::runtime_error("CPU profile configuration failed: "+error);
	}
	if(capture_interval&&capture.empty())throw std::runtime_error("--capture-every-instructions requires --capture");
	if(video.path.empty()&&video_option_used)throw std::runtime_error("--video-fps/--video-scale/--video-codec/--video-queue/--ffmpeg require --video PATH");
  std::unique_ptr<ps1::WaveWriter> writer;if(!wav.empty())writer=std::make_unique<ps1::WaveWriter>(wav);
  // Recording is passive: the recorder only reads the GPU at the VBlank tick and never changes machine state (see video_recorder.hpp).
  std::unique_ptr<ps1::VideoRecorder> recorder;
  if(!video.path.empty())recorder=std::make_unique<ps1::VideoRecorder>(bus,bus.gpu,video);
	auto save_capture=[&](const std::string& prefix){
	const auto result=ps1::save_debug_images_detailed(bus,std::filesystem::path(prefix));
	if(!result.success()){
	 for(const auto& file:result.files)if(!file.success)std::cerr<<"Capture failed: "<<file.path.u8string()<<" operation="<<file.error<<" error="<<file.error_code<<" bytes_written="<<file.bytes_written<<" bytes_verified="<<file.bytes_verified<<"\n";
	 return false;
	}
	std::cout<<"Capture verified: prefix="<<prefix<<" framebuffer="<<result.framebuffer_width<<"x"<<result.framebuffer_height<<" pixel_format="<<result.pixel_format<<" bytes_written="<<result.total_bytes_written()<<" bytes_verified="<<result.total_bytes_verified()<<"\n";
	return true;
   };
   cpu.fast_run_enabled=fast_run;cpu.jit_enabled=jit;
   // Run in batches that end exactly where the per-step loop used to act: every 4096 instructions for the WAV writer,
   // every capture interval, and at the step limit. Cpu::run() stops by itself on a BIOS SystemError.
   std::signal(SIGINT,on_stop_signal);std::signal(SIGTERM,on_stop_signal);
   uint64_t last_capture=0,completed=0;bool stopped_by_signal=false;
   const auto started=std::chrono::steady_clock::now();
   while(completed<steps){
    if(stop_requested){stopped_by_signal=true;break;}
    uint64_t stop=steps;
    if(steps-completed>max_batch)stop=completed+max_batch;
    if(writer)stop=std::min(stop,(completed/4096+1)*4096);
    if(capture_interval)stop=std::min(stop,(completed/capture_interval+1)*capture_interval);
    completed+=cpu.run(stop-completed);
    if(cpu.bios_system_error){std::cerr<<cpu.failure_summary()<<"\n"<<cpu.diagnostic();return 1;}
    if(recorder&&recorder->failed()){recorder->finish();return 3;} // finish() throws with the encoder error
    if(writer&&completed%4096==0)writer->append(bus.spu.audio);
    if(capture_interval&&completed%capture_interval==0){if(!save_capture(capture+"-"+std::to_string(completed)))return 2;last_capture=completed;}
   }
   if(stopped_by_signal)std::cerr<<"Stopped by signal after "<<completed<<" instructions\n";
   if(stats){
    const double seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
    std::cerr<<"Stats: instructions="<<completed<<" seconds="<<seconds<<" MIPS="<<(seconds>0?completed/seconds/1e6:0.0)
             <<" fast_run="<<(fast_run?"on":"off")<<" jit="<<(jit?"on":"off")<<"\n";
    const auto& r=cpu.run_stats;
    std::cerr<<"Stats: exact="<<r.exact<<" deferred="<<r.deferred<<" fast="<<r.fast<<" idle_skipped="<<r.idle_skipped<<" phases="<<r.phases<<" syncs="<<r.syncs<<"\n";
   }
  if(writer){writer->append(bus.spu.audio);writer->finish();}
   if(recorder){recorder->finish();std::cerr<<ps1::VideoRecorder::summary(video,recorder->stats())<<"\n";}
   if(!capture.empty()&&(!capture_interval||last_capture!=completed)){
	const std::string prefix=capture_interval?capture+"-"+std::to_string(completed):capture;
	if(!save_capture(prefix))return 2;
   }
  std::cout<<cpu.diagnostic();return 0;
   }catch(const std::exception& e){
#ifdef _WIN32
#endif
	 std::cerr<<"Stopped: "<<e.what()<<"\nUsage: ps1_lab [--demo | --exe file --steps N | --disc file.cue --steps N | --bios bios.bin [--disc file.cue] --steps N|unlimited [--wav output.wav] [--capture prefix [--capture-every-instructions N]] [--video out.mp4 [--video-fps N] [--video-scale 1-4] [--video-codec h264|h265|mpeg4] [--video-queue N] [--ffmpeg path]]] [--fast-run on|off] [--jit on|off] [--stats on|off]\n";return 1;
  }catch(...){
#ifdef _WIN32
#endif
   std::cerr<<"Stopped: non-standard exception\n";return 1;
  }
}
