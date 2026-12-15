// Timers that only count down (CD sector/response/IRQ delays, SIO transfer/ACK timers) are batched by Cpu::run()/tick_timers_batch().
// While the CD controller is reading, Cdrom::tick() only counts sector_delay down until the tick that fetches the next
// sector. Cpu::run() and Bus::tick_timers_batch() batch those ticks; this test proves the batched path is bit-identical
// to one tick per instruction (Cpu::step) across many sector boundaries and random run() chunk sizes.
#include "core.hpp"
#include <cstdint>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <stdexcept>
namespace {
void ck(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
struct Machine{
 ps1::Bus bus;ps1::Cpu cpu{bus};
 explicit Machine(const char* cue){
  bus.cd.mount(cue);
  auto w=[&](unsigned p,uint8_t v){bus.write8(0x1f801800+p,v);};
  auto settle=[&](unsigned n){for(unsigned i=0;i<n;i++)bus.tick_timers();};
  auto ack=[&](){w(0,1);w(3,7);w(0,0);};
  w(1,0x01);settle(60000);ack();            // GetStat
  w(0,0);w(2,0);w(2,2);w(2,0);w(1,0x02);settle(60000);ack(); // Setloc 00:02:00
  w(0,0);w(1,0x06);settle(60000);ack();     // ReadN: sectors keep arriving every sector_interval() ticks
  bus.irq_mask=0;
  cpu.reset(0x1000);cpu.cop0[12]=0x401;
  // loop: lw r4,0(r8) ; addiu r4,r4,1 ; sw r4,0(r8) ; lui r9,0x1f80 ; lw r10,0x1070(r9) ; addu r11,r11,r10 ; j loop ; nop
  const uint32_t code[]={0x8d040000,0x24840001,0xad040000,0x3c091f80,0x8d2a1070,0x016a5821,0x08000400,0};
  for(unsigned i=0;i<8;i++)bus.write32(0x1000+i*4,code[i]);
  cpu.r[8]=0x2000;
 }
};
std::string state(Machine& m){
 std::ostringstream o;auto& c=m.cpu;auto& b=m.bus;
 o<<c.instructions<<' '<<c.pc<<' '<<c.deferred_ticks<<'|';for(auto v:c.r)o<<v<<',';
 o<<'|'<<b.cd.clocks<<' '<<b.cd.sector_delay<<' '<<b.cd.sectors_read<<' '<<b.cd.lba<<' '<<unsigned(b.cd.flag)<<' '<<b.cd.sector_pending
  <<'|'<<b.irq_status<<' '<<b.spu.sample_clock;
 for(const auto& t:b.timers)o<<' '<<t.count<<'/'<<t.mode;
 return o.str();
}
}
int main(int argc,char** argv){try{
 ck(argc==2,"need original CUE fixture");
 uint64_t chunks=0,sectors=0;
 // Part 3, bus level: CD command/response/IRQ delays and SIO0 pad transfers (timers that only count down) against per-tick ticking.
 for(unsigned seed=1;seed<=6;seed++){
  auto make=[&](){auto m=std::make_unique<ps1::Bus>();m->cd.mount(argv[1]);m->sio[0].connected=true;m->irq_mask=0;
   m->write16(0x1f80104a,0x0002);m->write16(0x1f801048,0x000d);m->write16(0x1f80104e,0x0088);return m;};
  auto ref=make(),fast=make();std::mt19937 rng(0x5100+seed);uint64_t total=0;
  auto sig=[&](ps1::Bus& b){std::ostringstream o;
   o<<b.cd.clocks<<' '<<b.cd.response_delay<<' '<<b.cd.irq_delay<<' '<<b.cd.sector_delay<<' '<<unsigned(b.cd.flag)<<' '<<b.cd.response.size()<<' '<<b.cd.events.size()<<' '<<b.cd.pending.size()<<' '<<b.cd.busy<<' '<<b.cd.reading<<'|'
    <<b.irq_status<<' '<<b.spu.sample_clock;
   for(auto& p:b.sio)o<<'|'<<p.status()<<' '<<p.tx_busy<<' '<<p.tx_delay<<' '<<p.tx_ready_delay<<' '<<p.ack_delay<<' '<<p.ack_width<<' '<<p.irq_reassert<<' '<<p.rx_count<<' '<<p.ack_events<<' '<<p.tx_completions<<' '<<p.history_count<<' '<<p.irq;
   for(const auto& t:b.timers)o<<' '<<t.count<<'/'<<t.mode;return o.str();};
  uint64_t cd_cmds=0,sio_bytes=0;
  while(total<6000000){
   // identical host action on both buses
   const unsigned op=rng()%8;
   const unsigned pick=rng(),param=rng();
   for(ps1::Bus* b:{ref.get(),fast.get()}){
    auto w=[&](unsigned port,uint8_t v){b->write8(0x1f801800+port,v);};
    if(op==0&&!b->sio[0].tx_busy){ // digital pad poll: 01 42 00 00 00, DTR dropped between polls
     static const uint8_t poll[]={0x01,0x42,0x00,0x00,0x00};const unsigned k=unsigned(sio_bytes%5);
     if(k==0)b->write16(0x1f80104a,0x0002);
     b->write16(0x1f80104a,0x1003);b->write8(0x1f801040,poll[k]);
    }
    else if(op==1&&!b->cd.busy&&b->cd.pending.empty()&&b->cd.response_delay==0){w(0,0);const uint8_t cmds[]={0x01,0x19,0x01,0x0a};w(1,cmds[pick%4]);}
    else if(op==2){w(0,1);w(3,7);w(0,0);b->write16(0x1f80104a,0x1013);for(unsigned k=0;k<4;k++)(void)b->read8(0x1f801040);}
   }
   if(op==1)cd_cmds++;if(op==0)sio_bytes++;
   const unsigned n=1+rng()%(rng()%3==0?4000:60);
   for(unsigned i=0;i<n;i++)ref->tick_timers();
   fast->tick_timers_batch(n);total+=n;chunks++;
   ck(sig(*ref)==sig(*fast),"timer batching diverged from per-tick ticking (CD response/IRQ delay or SIO transfer)");
  }
  ck(cd_cmds>20&&sio_bytes>20,"scenario must issue CD commands and SIO bytes");
  ck(ref->sio[0].tx_completions>=10&&ref->sio[0].ack_events>=1,"SIO scenario must complete transfers and raise ACK");
  sectors+=ref->cd.sectors_read;
 }
 // Part 1, bus level: one tick_timers() per clock (always the full Cdrom::tick) is the reference for tick_timers_batch().
 for(unsigned seed=1;seed<=4;seed++){
  Machine ref(argv[1]),fast(argv[1]);std::mt19937 rng(seed);uint64_t total=0;
  while(total<5000000){
   const unsigned n=1+rng()%(rng()%3==0?5000:40);
   for(unsigned i=0;i<n;i++)ref.bus.tick_timers();
   fast.bus.tick_timers_batch(n);total+=n;chunks++;
   ck(state(ref)==state(fast),"tick_timers_batch diverged from per-tick ticking while the CD was reading");
   if(rng()%64==0)for(Machine* m:{&ref,&fast}){m->bus.cd.sector_pending=false;m->bus.write8(0x1f801800,1);m->bus.write8(0x1f801803,7);m->bus.write8(0x1f801800,0);}
  }
  sectors+=ref.bus.cd.sectors_read;ck(ref.bus.cd.sectors_read>=5,"bus-level test must cross several sector boundaries");
 }
 for(unsigned seed=1;seed<=6;seed++){
  Machine serial(argv[1]),batched(argv[1]);batched.cpu.fast_run_enabled=true;serial.cpu.fast_run_enabled=false;
  ck(serial.bus.cd.reading&&batched.bus.cd.reading,"fixture must be reading");
  std::mt19937 rng(seed);uint64_t total=0;
  while(total<5000000){
   const uint64_t n=1+rng()%(rng()%4==0?200000:2000);
   for(uint64_t i=0;i<n;i++)serial.cpu.step();
   uint64_t done=0;while(done<n)done+=batched.cpu.run(n-done);
   total+=n;chunks++;
   ck(state(serial)==state(batched),"run() diverged from step() while the CD was reading");
   // The same host action on both machines at a chunk boundary: the CPU has drained the sector buffer, so the drive may fetch the
   // next sector once sector_delay reaches 0 (otherwise it waits with sector_pending set, which is also a state worth covering).
   if(rng()%3){
    for(Machine* m:{&serial,&batched}){m->bus.cd.sector_pending=false;m->bus.write8(0x1f801800,1);m->bus.write8(0x1f801803,7);m->bus.write8(0x1f801800,0);} // ack INT1
   }
  }
  sectors+=serial.bus.cd.sectors_read;
  ck(serial.bus.cd.sectors_read>=5,"test must cross several sector boundaries");
 }
 std::cout<<"PASS: Cpu::run equals step() while CD is reading ("<<chunks<<" chunks, "<<sectors<<" sectors)\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
