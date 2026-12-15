// Contention probe: BIOS-driven Runner + simulated Audio worker + simulated UI thread,
// using the same lock pattern as audio_win32.cpp / the removed Win32 frontend (winmain.cpp).
#include "core.hpp"
#include "runner.hpp"
#if __has_include("machine_mutex.hpp")
#include "machine_mutex.hpp"
using Mx=ps1::MachineMutex; static const char* kKind="FIFO ticket (MachineMutex)";
#else
using Mx=std::mutex; static const char* kKind="std::mutex";
#endif
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <thread>
#include <vector>
using Clock=std::chrono::steady_clock;
static double ms(Clock::duration d){return std::chrono::duration<double,std::milli>(d).count();}
static double pct(std::vector<double> v,double p){if(v.empty())return 0;std::sort(v.begin(),v.end());return v[size_t(p*(v.size()-1))];}
int main(int argc,char** argv){
 const char* bios=argv[1];const bool paced=argc>2&&argv[2][0]=='p';const double seconds=argc>3?atof(argv[3]):10;
 auto bus=std::make_unique<ps1::Bus>();ps1::Cpu cpu(*bus);bus->load_bios(bios);cpu.reset();
 Mx machine;ps1::Runner runner(cpu,machine);
 std::atomic<bool> stop{false};
 std::vector<double> audio_wait,audio_gap,ui_wait;uint64_t audio_frames=0,generated=0;
 std::thread audio([&]{ // same pattern as AudioOutput::run
  Clock::time_point last{};
  while(!stop){std::this_thread::sleep_for(std::chrono::milliseconds(4));
   std::deque<int16_t> incoming;const auto t0=Clock::now();
   {std::lock_guard<Mx> lock(machine);const auto acq=Clock::now();audio_wait.push_back(ms(acq-t0));incoming.swap(bus->spu.audio);generated=bus->spu.generated_frames;
    if(last.time_since_epoch().count()){audio_gap.push_back(ms(acq-last));}
    last=acq;}
   audio_frames+=incoming.size()/2;}
 });
 std::thread ui([&]{ // same pattern as the paint/state poll of the removed Win32 frontend: ~60 Hz, short critical section
  while(!stop){std::this_thread::sleep_for(std::chrono::milliseconds(16));
   const auto t0=Clock::now();
   {std::lock_guard<Mx> lock(machine);ui_wait.push_back(ms(Clock::now()-t0));
    const auto end=Clock::now()+std::chrono::microseconds(200);while(Clock::now()<end){}}
  }
 });
 const auto start=Clock::now();runner.start(paced);
 std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
 stop=true;audio.join();ui.join();
 uint64_t instr,gen,drop;{std::lock_guard<Mx> lock(machine);instr=cpu.instructions;gen=bus->spu.generated_frames;drop=bus->spu.dropped_frames;}
 const double wall=std::chrono::duration<double>(Clock::now()-start).count();
 const double rw=double(runner.machine_lock_wait_nanoseconds())/1e6;runner.stop();
 double aw=0,uw=0;for(double x:audio_wait)aw+=x;for(double x:ui_wait)uw+=x;
 printf("mutex=%s mode=%s wall=%.2fs\n",kKind,paced?"paced":"unpaced",wall);
 printf("  runner : %.1f MIPS | emulated %.3fx realtime | wait %.2f ms/s\n",instr/wall/1e6,gen/44100.0/wall,rw/wall);
 printf("  audio  : pickups=%zu (ideal ~%d) | wait %.1f ms/s | wait p95=%.2f max=%.2f ms | gap p95=%.2f max=%.2f ms\n",audio_wait.size(),int(wall*1000/4),aw/wall,pct(audio_wait,.95),pct(audio_wait,1.0),pct(audio_gap,.95),pct(audio_gap,1.0));
 printf("  ui     : polls=%zu (ideal ~%d) | wait %.1f ms/s | wait p95=%.2f max=%.2f ms\n",ui_wait.size(),int(wall*1000/16),uw/wall,pct(ui_wait,.95),pct(ui_wait,1.0));
 printf("  spu    : frames generated=%llu picked up=%llu dropped(overflow)=%llu\n",(unsigned long long)gen,(unsigned long long)audio_frames,(unsigned long long)drop);
 return 0;}
