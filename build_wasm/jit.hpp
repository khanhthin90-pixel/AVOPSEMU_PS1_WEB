#pragma once
// WebAssembly-only stand-in for ../../src/jit.hpp. The real one emits x86-64 machine code and its
// context layout assumes 8-byte pointers, so it cannot be compiled or run in wasm32.
// build_web.sh places this file next to a byte-identical copy of core.cpp; no other build sees it.
// It keeps only the names core.cpp uses. entry() is always false, so Cpu::run_fast never creates a Jit
// and every instruction stays on the existing interpreter path, whatever Cpu::jit_enabled says.
#ifndef __wasm__
#error "web/wasm_jit_stub/jit.hpp is only for the WebAssembly build; native builds must use src/jit.hpp"
#endif
// Same standard headers as the original, so core.cpp sees the same declarations.
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <vector>
namespace ps1 {
class Jit {
public:
    struct Ctx {
        uint32_t* regs; void* trace; uint8_t* ram; uint8_t* scratch;
        uint32_t pend_reg,pend_value;
        uint32_t isolated;
        uint32_t next_pc,done,ram_loads;
    };
    using Fn=void(*)(Ctx*);
    static constexpr unsigned max_len=32,min_len=3;
    struct Block {uint32_t pc=1;unsigned n=0,hits=0,lead=0;std::array<uint32_t,max_len> src{};Fn fn=nullptr;};
    uint64_t executed=0,compiled=0;
    Jit(int32_t,int32_t,uint32_t){}
    static constexpr bool entry(uint32_t){return false;}
    const Block* get(uint32_t,const uint8_t*,unsigned){return nullptr;}
};
}
