// SPU core: 256 KiB local store, 128 x 128-bit registers, MFC (DMA, atomics), channels.
#pragma once
#include <stdint.h>
#include <immintrin.h>

// Register layout is byte-reversed: big-endian byte i lives in b[15 - i], BE word j in w[3 - j], etc.
// Element-wise operations can then use native little-endian lanes; the preferred slot is w[3].
union alignas(16) SPUReg {
    uint8_t b[16]; int8_t sb[16]; uint16_t h[8]; int16_t sh[8]; uint32_t w[4]; int32_t sw[4];
    uint64_t d[2]; int64_t sd[2]; float f[4]; double df[2];
};

struct SPUThread {
    uint8_t* ls;                 // 256 KiB, big-endian contents
    SPUReg gpr[128];
    uint32_t pc, npc, srr0;
    // MFC parameter channels
    uint32_t mfc_lsa, mfc_eah, mfc_eal, mfc_size, mfc_tag, tag_mask, atomic_stat;
    bool atomic_pending;
    // reservation (getllar / putllc)
    bool res_valid; uint32_t res_ea; uint8_t res_data[128]; uint32_t res_ver;
    // events
    uint32_t event_mask, event_stat;
    // decrementer
    uint32_t dec_value; uint64_t dec_start_tb;
    // signal notification / mailboxes
    volatile uint32_t snr1, snr2; volatile bool snr1_valid, snr2_valid;
    uint32_t out_mbox; bool out_mbox_valid;
    uint32_t in_mbox[4]; volatile int in_mbox_count;
    // identity and hooks
    uint32_t id; void* user;
    void (*on_intr_mbox)(SPUThread& t, uint32_t value);              // ch30 (sys_spu_thread_send_event etc.)
    uint32_t (*on_read_inmbox)(SPUThread& t);                       // ch29 when empty
    bool (*on_stop)(SPUThread& t, uint32_t code);                   // true: keep running
    void (*on_sndsig)(SPUThread& t, uint32_t ea, uint32_t value);
    volatile bool stop_request; uint32_t stop_code;
    uint64_t insn_count; uint32_t poll;
    // interrupts and DMA list stall-and-notify
    bool ie; uint32_t stall_stat;
    struct { uint32_t cmd, lsa, list, n, i; bool active; } stall[32];
    // FIFO releases (a parked RSX jump overwritten by a put) held back until the commands behind them are written
    uint32_t rel_ea[16], rel_w[16], nrel;
    // recompiled-block cache: a block checked against the local store stays valid for this epoch = one program (spu_init_thread starts a new one).
    // A write into a 16-byte piece that holds checked code (store, DMA get, getllar) drops the blocks that reach into it (spu_code_written), no others.
    // [code_lo, code_hi) = quick test around all of it: jobs keep data between their code, which must not throw the checks away.
    uint32_t code_epoch, code_lo, code_hi;
    struct SpuBlockCache* bcache;   // 64K entries, kept across spu_init_thread
    uint32_t noloop;                // test switch (knob 7): with interrupts on, loops go through the dispatcher at every pass, as before
    uint8_t* code_map;              // one byte per 16 bytes of local store: bit k = word k there belongs to checked code
};
struct SpuBlockCache { const struct SpuBlockDef* def; uint32_t epoch; };
void spu_code_dirty(SPUThread& t);
void spu_code_written(SPUThread& t, uint32_t a, uint32_t size);
void spu_code_store(SPUThread& t, uint32_t a, __m128i v);   // a 16-byte store v is about to go to address a, which shares its piece with code
// May a block that jumps to its own start go round inside the block? An SPU interrupt has to be taken between two blocks, but the jobs run with interrupts
// enabled only for "DMA list stalled" (event 2), which nothing but the program's own DMA commands can raise, and a block with a loop in it has none.
static inline bool spu_may_loop(const SPUThread& t) { return !t.stop_request && (!t.ie || !(t.event_mask & ~2u) && !t.noloop); }
static inline void spu_ls_written(SPUThread& t, uint32_t a, uint32_t size) { if (a < t.code_hi && a + size > t.code_lo) spu_code_written(t, a, size); }

void spu_init_thread(SPUThread& t);
// Runs until a stop instruction whose handler returns false, or stop_request. Returns the stop code.
uint32_t spu_run(SPUThread& t);
void spu_tables_init();

// A recompiled basic block: valid when the local store at pc holds code[0..len). fn returns the instructions executed.
struct SpuBlockDef { uint32_t pc, len; const uint32_t* code; uint32_t (*fn)(SPUThread& t); };
