#pragma once
#include "ppu.h"
typedef void (*HleFn)(PPUContext&, uint8_t*);
struct HleReg { const char* name; HleFn fn; };
uint32_t hle_internal(const char* name, HleFn fn);
void rt_sleep_ms(unsigned ms);
void hle_init(uint8_t* m, uint32_t stub_begin, uint32_t stub_end);
bool hle_dispatch(PPUContext& c, uint8_t* m, uint32_t addr);
void hle_report();
uint32_t rt_guest_alloc(uint32_t size, uint32_t align);
[[noreturn]] void rt_exit_guest(int code);
extern bool g_hle_trace;
