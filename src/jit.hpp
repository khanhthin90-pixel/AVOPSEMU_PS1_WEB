#pragma once
// Small x86-64 JIT for straight-line blocks: integer ALU, LW, SW and a closing branch with an ALU delay slot.
// R3000A load delay: LW's value is held in r10d and written to the register by the NEXT instruction, after that
// instruction has read its operands and before it writes its own result (so its own write wins). A second load to the
// same register cancels the first. The pending load may enter and leave a block through Ctx.
// LW/SW only handle RAM and scratchpad. Anything else leaves the block BEFORE that instruction changes any state, and
// Cpu::run_fast takes it from there. Generated code never touches the stack or non-volatile registers (leaf function).
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <vector>
#if defined(_M_X64)||defined(__x86_64__)
#define AVOPS_JIT 1
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif
#endif
namespace ps1 {
class Jit {
public:
    // State shared with generated code (r11 points at it). Offsets are hard coded in the emitter.
    struct Ctx {
        uint32_t* regs; void* trace; uint8_t* ram; uint8_t* scratch;
        uint32_t pend_reg,pend_value; // in/out: load not yet written to its register
        uint32_t isolated;            // in: SR cache isolation; stores leave the block
        uint32_t next_pc,done,ram_loads; // out: resume address, instructions executed, loads that hit main RAM
    };
    using Fn=void(*)(Ctx*);
    static constexpr unsigned max_len=32,min_len=3;
    // lead: most device ticks that can be spent before the last instruction of the block starts.
    struct Block {uint32_t pc=1;unsigned n=0,hits=0,lead=0;std::array<uint32_t,max_len> src{};Fn fn=nullptr;};
    uint64_t executed=0;
    // hi_disp/lo_disp: byte offsets of HI and LO from the register array.
    int32_t hi_disp,lo_disp;
    uint32_t watched; // RAM offset of Bus::watched_byte: stores near it stay in the interpreter
    Jit(int32_t hi,int32_t lo,uint32_t watched_byte):hi_disp(hi),lo_disp(lo),watched(watched_byte){
#ifdef AVOPS_JIT
#ifdef _WIN32
        mem=static_cast<uint8_t*>(VirtualAlloc(nullptr,size,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
#else
        void* p=mmap(nullptr,size,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
        if(p!=MAP_FAILED)mem=static_cast<uint8_t*>(p);
#endif
#endif
    }
    ~Jit(){
#ifdef AVOPS_JIT
#ifdef _WIN32
        if(mem)VirtualFree(mem,0,MEM_RELEASE);
#else
        if(mem)munmap(mem,size);
#endif
#endif
    }
    Jit(const Jit&)=delete;Jit& operator=(const Jit&)=delete;
    static bool alu(uint32_t i){
        const unsigned op=i>>26,f=i&63;
        if(op>=9&&op<=15)return true;
        return op==0&&(f==0||f==2||f==3||f==4||f==6||f==7||(f>=16&&f<=19)||(f>=24&&f<=27)||f==33||(f>=35&&f<=39)||f==42||f==43);
    }
    static bool memory(uint32_t i){const unsigned op=i>>26;return op==35||op==43;} // LW, SW
    static bool entry(uint32_t i){return alu(i)||memory(i)||branch(i);}
    // J, JAL, JR, JALR, BLTZ/BGEZ(AL), BEQ, BNE, BLEZ, BGTZ. Short backward conditionals stay interpreted so idle-loop skip still sees them.
    static bool branch(uint32_t i){
        const unsigned op=i>>26;
        if(op==0)return (i&63)==8||(i&63)==9;
        if(op==2||op==3)return true;
        if(op==1)return uint32_t(int32_t(int16_t(i))+8)>=8;
        return op>=4&&op<=7&&uint32_t(int32_t(int16_t(i))+8)>=8;
    }
    // code: guest bytes at pc; avail: words left in that region. Source words are compared on every hit (self-modifying code).
    const Block* get(uint32_t pc,const uint8_t* code,unsigned avail){
        if(!mem)return nullptr;
        // Fast negative path: a PC already found too short to compile (same first word) costs one load and one compare.
        uint32_t w0;std::memcpy(&w0,code,4);
        const Cold& known=cold[(pc>>2)&(table_slots-1)];
        if(known.pc==pc&&known.word==w0)return nullptr;
        auto& slot=blocks[(pc>>2)&(table_slots-1)];
        if(!slot)slot=std::make_unique<Block>();
        Block& b=*slot;
        if(b.pc==pc&&std::memcmp(code,b.src.data(),(b.n?b.n:1)*4)==0)return ready(b);
        b.hits=0;b.fn=nullptr;
        unsigned n=0;
        for(;n<max_len&&n<avail;n++){
            uint32_t w;std::memcpy(&w,code+n*4,4);
            const uint32_t v=(pc+n*4)&0x1fffffffu;
            if(v>=0xa0&&v<=0xc0)break;
            if(branch(w)&&n+1<avail&&n+1<max_len){ // branch plus ALU delay slot ends the block
                uint32_t next;std::memcpy(&next,code+n*4+4,4);
                if(alu(next)&&!(v+4>=0xa0&&v+4<=0xc0)){b.src[n]=w;b.src[n+1]=next;n+=2;}
                break;
            }
            if(!alu(w)&&!memory(w))break;
            b.src[n]=w;
        }
        b.pc=pc;
        if(n<min_len){std::memcpy(b.src.data(),code,4);b.n=0;cold[(pc>>2)&(table_slots-1)]={pc,w0};return nullptr;}
        b.n=n;
        cold[(pc>>2)&(table_slots-1)].pc=1; // this PC is compilable now: drop any stale negative entry
        return ready(b);
    }
    static constexpr unsigned hot=16; // compile only after this many visits; cold code stays interpreted
    uint64_t compiled=0;
private:
    const Block* ready(Block& b){
        if(b.fn)return &b;
        if(!b.n||++b.hits<hot||!compile(b))return nullptr;
        compiled++;return &b;
    }
    // 4 MiB of code (was 1 MiB: the BIOS alone filled it after ~900 blocks and every reset recompiled everything).
    // 65536 block slots (was 4096: two hot loops 16 KB apart evicted each other on every visit).
    static constexpr size_t size=4u<<20,max_block_bytes=max_len*256+64,table_slots=65536;
    struct Cold {uint32_t pc=1,word=0;}; // pc=1 is never a valid (4-byte aligned) block address
    uint8_t* mem=nullptr;size_t used=0;
    std::array<std::unique_ptr<Block>,table_slots> blocks{};
    std::array<Cold,table_slots> cold{};
    void put(std::initializer_list<int> l){for(int x:l)mem[used++]=uint8_t(x);}
    void put32(uint32_t v){std::memcpy(mem+used,&v,4);used+=4;}
    // Emits a rel32 jump (opcode bytes given) and returns the position of the displacement for land().
    size_t jump(std::initializer_list<int> opcode){put(opcode);const size_t at=used;put32(0);return at;}
    void land(size_t at){const uint32_t rel=uint32_t(used-(at+4));std::memcpy(mem+at,&rel,4);}
    // Effective address check for LW/SW. On success rdx = host pointer. Every failure jumps to this instruction's exit
    // stub (positions appended to 'out'). Changes only eax, rdx, flags and, for a RAM load, Ctx::ram_loads.
    void address(const Block& b,uint32_t i,std::vector<size_t>& out){
        const bool store=(i>>26)==43;
        put({0x41,0x8B,0x40,int(((i>>21)&31)*4)});                 // mov eax,R[rs] (old value if rs is loading)
        put({0x05});put32(uint32_t(int32_t(int16_t(i))));            // add eax,imm
        put({0xA9});put32(3);out.push_back(jump({0x0F,0x85}));       // misaligned
        put({0x25});put32(0x1fffffffu);                              // physical address
        put({0x3D});put32(0x800000u);const size_t to_ram=jump({0x0F,0x82});
        put({0x2D});put32(0x1f800000u);put({0x3D});put32(0x400);out.push_back(jump({0x0F,0x83}));
        if(store){put({0x41,0x83,0x7B,0x28,0x00});out.push_back(jump({0x0F,0x85}));}
        put({0x49,0x8B,0x53,0x18});                                  // mov rdx,ctx.scratch
        const size_t join=jump({0xE9});
        land(to_ram);
        put({0x25});put32(0x1fffffu);                                // 2 MiB RAM mirrors
        if(store){
            put({0x41,0x83,0x7B,0x28,0x00});out.push_back(jump({0x0F,0x85}));
            put({0x8D,0x90});put32(0u-(watched-7));put({0x83,0xFA,14});out.push_back(jump({0x0F,0x86}));
            if((b.pc&0x1fffffffu)<0x800000u){ // store into this block: the interpreter must refetch
                put({0x8D,0x90});put32(0u-(b.pc&0x1fffffu));put({0x81,0xFA});put32(b.n*4);out.push_back(jump({0x0F,0x82}));
            }
        }
        put({0x49,0x8B,0x53,0x10});                                  // mov rdx,ctx.ram
        if(!store)put({0x41,0xFF,0x43,0x34});                        // ctx.ram_loads++
        land(join);
        put({0x48,0x01,0xC2});                                       // add rdx,rax
    }
    bool protect(size_t from,bool exec){
        const size_t first=from&~size_t(4095),last=(from+max_block_bytes+4095)&~size_t(4095),len=(last<size?last:size)-first;
#ifndef AVOPS_JIT
        (void)exec;(void)len;return false;
#elif defined(_WIN32)
        DWORD old;
        if(!VirtualProtect(mem+first,len,exec?PAGE_EXECUTE_READ:PAGE_READWRITE,&old))return false;
        if(exec)FlushInstructionCache(GetCurrentProcess(),mem+first,len);
        return true;
#else
        return mprotect(mem+first,len,exec?PROT_READ|PROT_EXEC:PROT_READ|PROT_WRITE)==0;
#endif
    }
    bool compile(Block& b){
        if(used+max_block_bytes>size){used=0;for(auto& x:blocks)if(x){x->fn=nullptr;x->hits=0;}}
        const size_t start=used;
        if(!protect(start,false))return false;
        static_assert(offsetof(Ctx,trace)==8&&offsetof(Ctx,ram)==16&&offsetof(Ctx,scratch)==24&&offsetof(Ctx,pend_reg)==32
            &&offsetof(Ctx,pend_value)==36&&offsetof(Ctx,isolated)==40&&offsetof(Ctx,next_pc)==44&&offsetof(Ctx,done)==48
            &&offsetof(Ctx,ram_loads)==52,"JIT context layout");
#ifdef _WIN32
        put({0x49,0x89,0xCB});                                  // r11=ctx (rcx)
#else
        put({0x49,0x89,0xFB});                                  // r11=ctx (rdi)
#endif
        put({0x4D,0x8B,0x03, 0x4D,0x8B,0x4B,0x08, 0x45,0x8B,0x53,0x24}); // r8=regs, r9=trace, r10d=pending value
        put({0x41,0xC7,0x43,0x2C});put32(b.pc+b.n*4);           // ctx.next_pc
        struct Exit {unsigned k,pend;std::vector<size_t> jumps;};
        std::vector<Exit> exits;
        unsigned pend=0; // register loaded by the previous instruction of this block (k==0: Ctx::pend_reg, at run time)
        b.lead=b.n-1;
        for(unsigned k=0;k+1<b.n;k++)if((b.src[k]>>26)==35)b.lead+=6;
        for(unsigned k=0;k<b.n;k++){
            const uint32_t i=b.src[k],imm=uint32_t(int32_t(int16_t(i)));
            const unsigned op=i>>26,f=i&63,s=(i>>21)&31,t=(i>>16)&31,d=op?t:(i>>11)&31,sh=(i>>6)&31;
            const uint32_t at=k*24; // Cpu::Trace: pc, opcode, rs, rt, load_reg, load_value
            auto imm_field=[&](uint32_t off,uint32_t v){put({0x41,0xC7,0x81});put32(at+off);put32(v);};
            if(memory(i)){Exit e{k,pend,{}};address(b,i,e.jumps);exits.push_back(std::move(e));} // before any state change
            imm_field(0,b.pc+k*4);imm_field(4,i);
            if(k==0)put({0x41,0x8B,0x43,0x20, 0x41,0x89,0x41,0x10});else imm_field(16,pend);
            put({0x45,0x89,0x91});put32(at+20);
            put({0x41,0x8B,0x40,int(s*4)});put({0x41,0x89,0x81});put32(at+8);   // eax=rs
            put({0x41,0x8B,0x48,int(t*4)});put({0x41,0x89,0x89});put32(at+12);  // ecx=rt
            // Operands are read: now the pending load reaches its register.
            if(k==0){ // eax=ctx.pend_reg; R[eax]=r10d; R[0]=0; eax=rs again
                put({0x41,0x8B,0x43,0x20, 0x45,0x89,0x14,0x80, 0x41,0xC7,0x00});put32(0);put({0x41,0x8B,0x81});put32(8);
            }else if(pend)put({0x45,0x89,0x50,int(pend*4)});
            if(op==35){
                if(t&&(k==0||pend==t))put({0x41,0x89,0x48,int(t*4)}); // load cancel: drop the earlier load of rt
                put({0x44,0x8B,0x12});pend=t;                          // r10d=[rdx]
                continue;
            }
            pend=0;
            if(op==43){put({0x89,0x0A});continue;}                     // [rdx]=ecx (value before the pending load)
            if(branch(i)&&k+2==b.n){ // not the delay slot
                const uint32_t ip=b.pc+k*4;
                if(op==0){
                    put({0x41,0x89,0x43,0x2C});                        // JR/JALR: next=rs (read before the link write)
                    const unsigned link=(i>>11)&31;
                    if(f==9&&link){put({0x41,0xC7,0x40,int(link*4)});put32(ip+8);}
                }else if(op==2||op==3){
                    put({0x41,0xC7,0x43,0x2C});put32(((ip+4)&0xf0000000u)|((i&0x3ffffffu)<<2));
                    if(op==3){put({0x41,0xC7,0x40,0x7C});put32(ip+8);} // r31
                }else{                                                  // eax still holds rs, even when rs is r31
                    if(op==1&&(t&0x1e)==0x10){put({0x41,0xC7,0x40,0x7C});put32(ip+8);}
                    if(op==4||op==5)put({0x39,0xC8});else put({0x85,0xC0});
                    const int cc=op==1?((t&1)?0x49:0x48):op==4?0x44:op==5?0x45:op==6?0x4E:0x4F;
                    put({0xBA});put32(ip+4+(imm<<2));put({0xB8});put32(ip+8); // mov keeps flags
                    put({0x0F,cc,0xC2, 0x41,0x89,0x43,0x2C});          // cmovcc eax,edx; ctx.next_pc=eax
                }
                continue;
            }
            if(op==0&&f>=16&&f<=27){
                auto mem32=[&](int opcode,int modrm,int32_t disp){put({0x41,opcode,modrm});put32(uint32_t(disp));};
                if(f==16||f==18){mem32(0x8B,0x80,f==16?hi_disp:lo_disp);if(d)put({0x41,0x89,0x40,int(d*4)});}
                else if(f==17||f==19)mem32(0x89,0x80,f==17?hi_disp:lo_disp); // MTHI/MTLO: eax=rs
                else{
                    // eax=rs, ecx=rt. x86 traps on x/0 and INT_MIN/-1, so IDIV/DIV never see those inputs.
                    if(f<=25)put({0xF7,f==24?0xE9:0xE1});
                    else if(f==26)put({0x85,0xC9, 0x74,0x10,              // b==0 -> zero
                        0x83,0xF9,0xFF, 0x75,0x06,                        // b!=-1 -> normal
                        0xF7,0xD8, 0x31,0xD2, 0xEB,0x10,                  // b==-1: q=-a, r=0
                        0x99, 0xF7,0xF9, 0xEB,0x0B,                       // normal: cdq; idiv ecx
                        0x89,0xC2, 0xC1,0xF8,0x1F, 0x83,0xE0,0x02, 0x83,0xE8,0x01}); // zero: hi=a, lo=a<0?1:-1
                    else put({0x85,0xC9, 0x74,0x06, 0x31,0xD2, 0xF7,0xF1, 0xEB,0x07,
                        0x89,0xC2, 0xB8,0xFF,0xFF,0xFF,0xFF});            // b==0: hi=a, lo=-1
                    mem32(0x89,0x80,lo_disp);mem32(0x89,0x90,hi_disp);
                }
                continue;
            }
            if(op==0){
                if(f<=3){put({0x89,0xC8, 0xC1,f==0?0xE0:f==2?0xE8:0xF8,int(sh)});}
                else if(f<=7){put({0x91, 0xD3,f==4?0xE0:f==6?0xE8:0xF8});} // xchg: eax=rt, cl=rs
                else if(f==33)put({0x01,0xC8});
                else if(f==35)put({0x29,0xC8});
                else if(f==36)put({0x21,0xC8});
                else if(f==37)put({0x09,0xC8});
                else if(f==38)put({0x31,0xC8});
                else if(f==39)put({0x09,0xC8,0xF7,0xD0});
                else put({0x39,0xC8, 0x0F,f==42?0x9C:0x92,0xC0, 0x0F,0xB6,0xC0});
            }else if(op==10||op==11){put({0x3D});put32(imm);put({0x0F,op==10?0x9C:0x92,0xC0, 0x0F,0xB6,0xC0});}
            else{
                put({op==9?0x05:op==12?0x25:op==13?0x0D:op==14?0x35:0xB8});
                put32(op==9?imm:op==15?i<<16:i&0xffff);
            }
            if(d)put({0x41,0x89,0x40,int(d*4)});
        }
        put({0x41,0xC7,0x43,0x30});put32(b.n);                  // ctx.done
        put({0x41,0xC7,0x43,0x20});put32(pend);put({0x45,0x89,0x53,0x24, 0xC3});
        for(const Exit& e:exits){                               // leave before instruction e.k
            for(size_t j:e.jumps)land(j);
            put({0x41,0xC7,0x43,0x30});put32(e.k);
            put({0x41,0xC7,0x43,0x2C});put32(b.pc+e.k*4);
            if(e.k){put({0x41,0xC7,0x43,0x20});put32(e.pend);}  // k==0: incoming pending load is still in ctx
            put({0x45,0x89,0x53,0x24, 0xC3});
        }
        assert(used-start<=max_block_bytes);
        b.fn=reinterpret_cast<Fn>(mem+start);
        if(protect(start,true))return true;
        b.fn=nullptr;return false;
    }
};
}
