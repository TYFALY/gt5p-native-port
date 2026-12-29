// cellSpurs: job chains run on host threads; each SPU job executes in the SPU interpreter (spu.cpp).
// Command list encoding (u64 per entry): low 3 bits = opcode, for opcode 7 bits 3..6 extend it.
//   JOB ea|0, RESET_PC 1, SYNC 2, NEXT ea|3, CALL ea|4, FLUSH 5, JOBLIST ea|6, GUARD ea|0xF, RET 0x77, END 0x7F.
#include "ppu.h"
#include "runtime.h"
#include "win_min.h"
#include "hle.h"
#include "spu.h"

static SRWLOCK g_sl = {nullptr};
static CONDITION_VARIABLE g_scv = {nullptr};
struct SLock { SLock() { AcquireSRWLockExclusive(&g_sl); } ~SLock() { ReleaseSRWLockExclusive(&g_sl); } };

struct Guard { uint32_t ea, count, init, auto_reset; };
static Guard g_guards[64]; static int g_nguards;
static Guard* find_guard(uint32_t ea) { for (int i = 0; i < g_nguards; i++) if (g_guards[i].ea == ea) return &g_guards[i]; return nullptr; }

struct JobChain {
    uint32_t ea, cmdlist, desc_size, spurs;
    volatile bool running, ended, shutdown;
    uint8_t* ls; SPUThread* spu;
    uint64_t jobs_run;
};
static JobChain g_chains[64]; static int g_nchains;
static JobChain* find_chain(uint32_t ea) { for (int i = 0; i < g_nchains; i++) if (g_chains[i].ea == ea) return &g_chains[i]; return nullptr; }

static bool g_spu_ready;
static int g_trace_jobs = 8;   // log the first few jobs

// ---- local store layout used for jobs
enum : uint32_t { LS_RET = 0x100, LS_CTX = 0x200, LS_DESC = 0x300, LS_BIN = 0x3000, LS_TOP = 0x40000 };

static bool job_stop(SPUThread& t, uint32_t code) { return false; }

// SPURS event ports: cellSpursAttachLv2EventQueue binds a port number of a SPURS instance to an lv2 queue.
uint32_t kernel_queue_push(uint32_t qid, uint64_t src, uint64_t d1, uint64_t d2, uint64_t d3);
struct PortBind { uint32_t spurs, port, queue; };
static PortBind g_ports[64]; static int g_nports;
static uint32_t port_queue(uint32_t spurs, uint32_t port) {
    for (int i = 0; i < g_nports; i++) if (g_ports[i].spurs == spurs && g_ports[i].port == port) return g_ports[i].queue;
    return 0;
}
static void job_intr_mbox(SPUThread& t, uint32_t v) {
    JobChain& jc = *(JobChain*)t.user;
    uint32_t code = v >> 24, port = code & 63, data0 = v & 0xFFFFFF, data1 = t.out_mbox;
    t.out_mbox_valid = false;
    if (code < 128) {   // 0..63 sys_spu_thread_send_event (answers in the inbound mailbox), 64..127 throw_event
        uint32_t q = port_queue(jc.spurs, port), r = 0x8001000A;   // EBUSY when nothing is attached
        if (q) r = kernel_queue_push(q, 0xFFFFFFFF53505501ull, 0x02000000u | 0xF0, ((uint64_t)port << 32) | data0, data1);
        if (!q) { rt_print("[SPU job] event on unbound port "); rt_print_dec(port); rt_print("\n"); }
        if (code < 64) { t.in_mbox[0] = r; t.in_mbox_count = 1; }
    } else {
        rt_print("[SPU job] interrupt mailbox "); rt_print_hex(v, 8); rt_print(" mbox "); rt_print_hex(data1, 8); rt_print("\n");
        t.in_mbox[0] = 0; t.in_mbox_count = 1;
    }
}

static inline uint32_t be32(const uint8_t* p) { return __builtin_bswap32(*(const uint32_t*)p); }
static inline uint16_t be16(const uint8_t* p) { return __builtin_bswap16(*(const uint16_t*)p); }
static inline void wbe32(uint8_t* p, uint32_t v) { *(uint32_t*)p = __builtin_bswap32(v); }

#include "debug.h"
extern GtDbg g_dbg;
static void run_job(JobChain& jc, uint32_t desc_ea) {
    uint8_t* m = g_mem; uint8_t* ls = jc.ls; SPUThread& t = *jc.spu;
    uint32_t dsz = jc.desc_size ? jc.desc_size : 0x80;
    const uint8_t* d = m + desc_ea;
    uint32_t bin_ea = be32(d + 4), bin_size = be16(d + 8) * 16u;
    uint32_t dma_list_n = be16(d + 10), use_inout = be32(d + 16);
    uint32_t size_in = be32(d + 20), size_out = be32(d + 24), size_stack = be16(d + 28) * 16u;
    uint32_t size_scratch = be32(d + 40);

    __builtin_memset(ls, 0, LS_TOP);
    __builtin_memcpy(ls + LS_DESC, d, dsz);
    __builtin_memcpy(ls + LS_BIN, m + bin_ea, bin_size);
    uint32_t free_ls = (LS_BIN + bin_size + 127) & ~127u;
    // input DMA list -> io buffer
    uint32_t io = free_ls, p = io;
    for (uint32_t i = 0; i < dma_list_n; i++) {
        uint32_t sz = be32(d + 48 + 8 * i) & 0x7FFF, ea = be32(d + 48 + 8 * i + 4);
        if (p + sz <= LS_TOP) __builtin_memcpy(ls + p, m + ea, sz);
        p += (sz + 15) & ~15u;
    }
    uint32_t io_size = size_in > (p - io) ? size_in : (p - io);
    if (use_inout == 0) io_size += size_out;
    uint32_t scratch = (io + io_size + 127) & ~127u;
    uint32_t heap = (scratch + size_scratch * 16 + 127) & ~127u;
    // context
    uint8_t* ctx = ls + LS_CTX;
    wbe32(ctx + 0, io); wbe32(ctx + 4, scratch); wbe32(ctx + 112, heap);
    // The later releases' jobs find their work area here (the header gives its size in the field after the stack size).
    { extern bool g_v1; if (!g_v1 && be16(d + 30)) wbe32(ctx + 32, heap); }
    // return stub: stop 0x3FFE
    wbe32(ls + LS_RET, 0x00003FFE);

    spu_init_thread(t);
    t.ls = ls; t.on_stop = job_stop; t.on_intr_mbox = job_intr_mbox; t.user = &jc;
    t.gpr[0].w[3] = LS_RET;
    t.gpr[1].w[3] = LS_TOP - 0x10;
    t.gpr[2].w[3] = size_stack;
    t.gpr[3].w[3] = LS_CTX;
    t.gpr[4].w[3] = LS_DESC;
    t.pc = LS_BIN;
    bool trace = g_trace_jobs > 0;
    if (trace) {
        g_trace_jobs--;
        rt_print("[SPURS] job "); rt_print_hex(desc_ea, 8); rt_print(" binary "); rt_print_hex(bin_ea, 8);
        rt_print(" size "); rt_print_hex(bin_size, 5); rt_print(" dma "); rt_print_dec(dma_list_n);
        rt_print(" in "); rt_print_hex(size_in, 5); rt_print(" out "); rt_print_hex(size_out, 5);
        rt_print(" heap "); rt_print_hex(heap, 5); rt_print("\n");
    }
    uint64_t tr0 = __builtin_ia32_rdtsc(); uint32_t code = spu_run(t); dbg_tr(g_dbg, 0xC0000000u | jc.ea, 8, bin_ea, tr0, __builtin_ia32_rdtsc());
    if (code != 0x3FFE) {
        rt_print("[SPURS] job "); rt_print_hex(desc_ea, 8); rt_print(" stopped with "); rt_print_hex(code, 4);
        rt_print(" at pc "); rt_print_hex(t.pc, 5); rt_print("\n");
    } else if (trace) {
        rt_print("[SPURS] job done, "); rt_print_dec(t.insn_count); rt_print(" instructions\n");
    }
    jc.jobs_run++;
}

static void chain_wait_guard(JobChain& jc, uint32_t ea) {
    SLock l;
    Guard* g = find_guard(ea);
    if (!g) return;
    while (g->count != 0 && !jc.shutdown) SleepConditionVariableSRW(&g_scv, &g_sl, 0xFFFFFFFFu, 0);
    if (g->auto_reset) g->count = g->init;
}

static DWORD WINAPI chain_thread(void* arg) {
    JobChain& jc = *(JobChain*)arg;
    uint8_t* m = g_mem;
    uint32_t pc = jc.cmdlist, stack[16]; int sp = 0;
    while (!jc.shutdown) {
        uint64_t cmd = __builtin_bswap64(*(uint64_t*)(m + pc));
        uint32_t ea = (uint32_t)cmd & ~0xFu, op = (uint32_t)cmd & 7;
        pc += 8;
        if (op == 7) op = (uint32_t)cmd & 0x7F;
        switch (op) {
        case 0: if (cmd) run_job(jc, (uint32_t)cmd & ~7u); break;
        case 1: pc = jc.cmdlist; break;            // RESET_PC
        case 2: break;                              // SYNC / LWSYNC / labels: jobs run in order
        case 3: pc = (uint32_t)cmd & ~7u; break;    // NEXT
        case 4: if (sp < 16) stack[sp++] = pc; pc = (uint32_t)cmd & ~7u; break;   // CALL
        case 5: break;                              // FLUSH
        case 6: {                                   // JOBLIST {u32 num, u32 size, u64 ea}
            uint32_t jl = (uint32_t)cmd & ~7u;
            uint32_t num = be32(m + jl), size = be32(m + jl + 4);
            uint32_t list = (uint32_t)__builtin_bswap64(*(uint64_t*)(m + jl + 8));
            for (uint32_t i = 0; i < num && !jc.shutdown; i++) run_job(jc, list + i * size);
            break; }
        case 0x07: jc.shutdown = true; break;       // ABORT
        case 0x0F: chain_wait_guard(jc, ea); break; // GUARD
        case 0x17: break;                           // SET_LABEL
        case 0x77: if (sp) pc = stack[--sp]; else jc.shutdown = true; break;   // RET
        case 0x7F: { SLock l; jc.ended = true; jc.running = false; WakeAllConditionVariable(&g_scv); return 0; }
        default:
            rt_print("[SPURS] unknown chain command "); rt_print_hex(cmd, 16); rt_print("\n");
            break;
        }
    }
    SLock l; jc.running = false; WakeAllConditionVariable(&g_scv);
    return 0;
}

#include "wkl.inc"

// ---- HLE entry points
static void h_CreateJobChain(PPUContext& c, uint8_t* m) {
    SLock l;
    JobChain* f = find_chain((uint32_t)c.r[4]);           // re-creating a chain at the same address reuses its slot
    if (f) { f->shutdown = true; WakeAllConditionVariable(&g_scv); while (f->running) SleepConditionVariableSRW(&g_scv, &g_sl, 0xFFFFFFFFu, 0); }
    JobChain& jc = f ? *f : g_chains[g_nchains < 64 ? g_nchains++ : 63];
    uint8_t* ls = jc.ls; SPUThread* spu = jc.spu;
    __builtin_memset(&jc, 0, sizeof(jc)); jc.ls = ls; jc.spu = spu;
    jc.spurs = (uint32_t)c.r[3]; jc.ea = (uint32_t)c.r[4]; jc.cmdlist = (uint32_t)c.r[5]; jc.desc_size = (uint32_t)c.r[6];
    c.r[3] = 0;
}
static void h_KickJobChain(PPUContext& c, uint8_t* m) {
    JobChain* jc;
    { SLock l;
      if (!g_spu_ready) { spu_tables_init(); g_spu_ready = true; }
      jc = find_chain((uint32_t)c.r[3]); if (!jc) { c.r[3] = 0x80410711; return; }
      if (jc->running) { c.r[3] = 0; return; }
      jc->running = true; jc->ended = false; jc->shutdown = false; }
    if (!jc->ls) {
        jc->ls = (uint8_t*)VirtualAlloc(nullptr, LS_TOP + 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        jc->spu = (SPUThread*)VirtualAlloc(nullptr, sizeof(SPUThread), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    }
    CreateThread(nullptr, 1 << 20, chain_thread, jc, 0, nullptr);
    c.r[3] = 0;
}
// The later releases describe a job chain in an attribute block first (the block's layout is ours: the game never
// reads it) and start it with cellSpursRunJobChain.
static void h_JobChainAttributeInitialize(PPUContext& c, uint8_t* m) {   // (jm revision, sdk revision, attr, job list, job size, ...)
    uint32_t a = (uint32_t)c.r[5]; st32(m, a, (uint32_t)c.r[6]); st32(m, a + 4, (uint32_t)c.r[7]); c.r[3] = 0;
}
static void h_CreateJobChainWithAttribute(PPUContext& c, uint8_t* m) {   // (spurs, chain, attr)
    uint32_t a = (uint32_t)c.r[5]; c.r[5] = ld32(m, a); c.r[6] = ld32(m, a + 4); h_CreateJobChain(c, m);
}
static void h_JobGuardInitialize(PPUContext& c, uint8_t* m) {
    SLock l;
    Guard* g = find_guard((uint32_t)c.r[4]);
    if (!g) g = &g_guards[g_nguards++ & 63];
    g->ea = (uint32_t)c.r[4]; g->init = g->count = (uint32_t)c.r[5]; g->auto_reset = (uint32_t)c.r[7];
    c.r[3] = 0;
}
static void h_JobGuardNotify(PPUContext& c, uint8_t* m) {
    SLock l;
    Guard* g = find_guard((uint32_t)c.r[3]);
    if (g && g->count) g->count--;
    WakeAllConditionVariable(&g_scv);
    c.r[3] = 0;
}
static void h_JobGuardReset(PPUContext& c, uint8_t* m) {
    SLock l; Guard* g = find_guard((uint32_t)c.r[3]); if (g) g->count = g->init; c.r[3] = 0;
}
static void h_ShutdownJobChain(PPUContext& c, uint8_t* m) {
    SLock l; JobChain* jc = find_chain((uint32_t)c.r[3]); if (jc) jc->shutdown = true; WakeAllConditionVariable(&g_scv); c.r[3] = 0;
}
static void h_AttachLv2EventQueue(PPUContext& c, uint8_t* m) {
    uint32_t spurs = (uint32_t)c.r[3], q = (uint32_t)c.r[4], pp = (uint32_t)c.r[5], dyn = (uint32_t)c.r[6];
    SLock l;
    uint32_t port = m[pp];
    if (dyn) { for (port = 16; port < 64 && port_queue(spurs, port); port++) {} m[pp] = (uint8_t)port; }
    if (port_queue(spurs, port)) { c.r[3] = 0x80410714; return; }   // CELL_SPURS_CORE_ERROR_BUSY
    g_ports[g_nports++ & 63] = {spurs, port, q};
    c.r[3] = 0;
}
static void h_DetachLv2EventQueue(PPUContext& c, uint8_t* m) {
    SLock l;
    for (int i = 0; i < g_nports; i++) if (g_ports[i].spurs == (uint32_t)c.r[3] && g_ports[i].port == (uint32_t)c.r[4]) g_ports[i].queue = 0, g_ports[i].spurs = 0;
    c.r[3] = 0;
}
static void h_JoinJobChain(PPUContext& c, uint8_t* m) {
    SLock l; JobChain* jc = find_chain((uint32_t)c.r[3]);
    while (jc && jc->running) SleepConditionVariableSRW(&g_scv, &g_sl, 0xFFFFFFFFu, 0);
    c.r[3] = 0;
}

extern const HleReg g_spurs_handlers[] = {
    {"cellSpursCreateJobChain", h_CreateJobChain}, {"cellSpursKickJobChain", h_KickJobChain},
    {"_cellSpursJobChainAttributeInitialize", h_JobChainAttributeInitialize},
    {"cellSpursCreateJobChainWithAttribute", h_CreateJobChainWithAttribute}, {"cellSpursRunJobChain", h_KickJobChain},
    {"cellSpursJobGuardInitialize", h_JobGuardInitialize}, {"cellSpursJobGuardNotify", h_JobGuardNotify},
    {"cellSpursJobGuardReset", h_JobGuardReset}, {"cellSpursShutdownJobChain", h_ShutdownJobChain},
    {"cellSpursJoinJobChain", h_JoinJobChain}, {"cellSpursAttachLv2EventQueue", h_AttachLv2EventQueue},
    {"cellSpursDetachLv2EventQueue", h_DetachLv2EventQueue},
    {"_cellSpursWorkloadAttributeInitialize", h_WorkloadAttributeInitialize},
    {"cellSpursWorkloadAttributeSetName", h_WorkloadAttributeSetName},
    {"cellSpursAddWorkloadWithAttribute", h_AddWorkloadWithAttribute},
    {"cellSpursGetWorkloadInfo", h_GetWorkloadInfo}, {"cellSpursReadyCountStore", h_ReadyCountStore},
    {"cellSpursRequestIdleSpu", h_RequestIdleSpu}, {"cellSpursShutdownWorkload", h_ShutdownWorkload},
    {"cellSpursWaitForWorkloadShutdown", h_WaitForWorkloadShutdown}, {"cellSpursRemoveWorkload", h_RemoveWorkload},
};
extern const size_t g_spurs_handler_count = sizeof(g_spurs_handlers) / sizeof(g_spurs_handlers[0]);
