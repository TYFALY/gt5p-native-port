#pragma once
#include <stdint.h>
#include "ppu.h"

enum { RT_ABORT_INDIRECT = 1, RT_ABORT_SYSCALL, RT_ABORT_TRAP, RT_ABORT_ILLEGAL };
extern uint8_t* g_mem;
extern void (*g_abort_hook)(int code, uint32_t addr);
extern unsigned long g_sandbox_thread;
bool rt_init_memory();
bool rt_load_elf(const uint8_t* elf, uint32_t size);
void rt_reload_data();
uint8_t* rt_read_file(const char* path, uint32_t* size);
extern "C" const char* rt_cmdline();                                  // command line + gt5p.ini options
extern "C" const char* rt_option(const char* key, char* buf, int cap); // value of "--key=" or nullptr
PPUFunc rt_lookup(uint32_t addr);
void rt_print(const char* s);
void rt_print_hex(uint64_t v, int digits);
void rt_print_dec(uint64_t v);
void rt_watch(uint32_t ea);
void rt_watch_range(uint32_t ea, uint32_t size);
// thread registry for the end-of-run state dump
struct PPUContext;
void rt_thread_register(PPUContext* c, void* host_thread);
void rt_thread_note(PPUContext* c, const char* what, uint32_t lr);   // what=nullptr: left the call
void rt_dump_threads();
void rt_dump(const char* path, uint32_t ea, uint32_t size);

extern uint32_t GUEST_TOC;   // the program's table pointer, read from its entry (boot.cpp)
