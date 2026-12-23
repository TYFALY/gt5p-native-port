// lv2 kernel objects for the port: PPU threads (host threads), mutex, cond, semaphore, event queue/port,
// timers, lwmutex/lwcond and mempools. One kernel lock guards all object state; every object waits on
// its own condition variable. Error codes follow the PS3 CELL_E* values.
#include "ppu.h"
#include "runtime.h"
#include "win_min.h"
#include "hle.h"

enum : uint32_t { K_OK = 0, K_EAGAIN = 0x80010001u, K_EINVAL = 0x80010002u, K_ENOMEM = 0x80010004u, K_ESRCH = 0x80010005u,
                  K_EDEADLK = 0x80010008u, K_EPERM = 0x80010009u, K_EBUSY = 0x8001000Au, K_ETIMEDOUT = 0x8001000Bu,
                  K_ECANCELED = 0x80010013u };

static SRWLOCK g_k = {nullptr};
struct KLock { KLock() { AcquireSRWLockExclusive(&g_k); } ~KLock() { ReleaseSRWLockExclusive(&g_k); } };

static uint64_t k_ms() { int64_t t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); return (uint64_t)t * 1000 / (uint64_t)f; }
// Waits on cv under g_k until pred() or the timeout (microseconds, 0 = forever). Returns false on timeout.
extern "C" __declspec(dllimport) HANDLE WINAPI CreateWaitableTimerExW(void*, const void*, DWORD, DWORD);
extern "C" __declspec(dllimport) int WINAPI SetWaitableTimer(HANDLE, const int64_t*, long, void*, void*, int);
extern "C" void rt_usleep(uint64_t us);
extern "C" void rt_yield();
#include "debug.h"
extern GtDbg g_dbg;
extern "C" void rt_usleep(uint64_t us) {   // Sleep() rounds a 100 us poll up to 1-2 ms, which adds up to whole frames
    if (us >= 20000) { Sleep((DWORD)((us + 999) / 1000)); return; }
    static struct { volatile uint32_t tid; HANDLE t; } tab[512];   // one timer per host thread (no TLS in this runtime)
    uint32_t me = GetCurrentThreadId(), i = (me >> 2) & 511; HANDLE t = nullptr;
    for (uint32_t k = 0; k < 512; k++, i = (i + 1) & 511) {
        uint32_t v = tab[i].tid, z = 0;
        if (v == me) { t = tab[i].t; break; }
        if (!v && __atomic_compare_exchange_n(&tab[i].tid, &z, me, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            t = tab[i].t = CreateWaitableTimerExW(nullptr, nullptr, 2 /* HIGH_RESOLUTION */, 0x1F0003); break; }
    }
    int64_t due = -(int64_t)(us ? us * 10 : 10);
    if (t && SetWaitableTimer(t, &due, 0, nullptr, nullptr, 0)) WaitForSingleObject(t, 100); else Sleep(1);
}
template <class P> static bool kwait(CONDITION_VARIABLE* cv, uint64_t timeout_us, P pred) {
    uint64_t deadline = timeout_us ? k_ms() + (timeout_us + 999) / 1000 : 0;
    while (!pred()) {
        DWORD ms = 0xFFFFFFFFu;
        if (timeout_us) { uint64_t now = k_ms(); if (now >= deadline) return pred(); ms = (DWORD)(deadline - now); }
        SleepConditionVariableSRW(cv, &g_k, ms, 0);
    }
    return true;
}

// ---- object table
enum KType : uint8_t { T_FREE, T_MUTEX, T_COND, T_SEMA, T_EQUEUE, T_EPORT, T_TIMER, T_THREAD, T_MEMPOOL };
struct KEvent { uint64_t src, d1, d2, d3; };
struct KObj {
    KType type; CONDITION_VARIABLE cv;
    // mutex
    uint32_t owner, count; bool recursive;
    // cond
    uint32_t mutex, waiters, tokens; uint32_t wq[64]; uint8_t wk[64]; uint32_t nwq;   // FIFO of waiting tids + woken flags
    // semaphore
    int32_t value, max;
    // event queue
    KEvent ev[128]; uint32_t ev_head, ev_count, ev_size; bool destroyed; uint64_t key;
    // event port / timer
    uint32_t queue; uint64_t name, d1, d2; uint64_t period_us, next_us; bool running;
    // thread
    PPUContext* ctx; bool done; uint64_t exit_val; uint32_t entry, toc;
    // mempool
    uint32_t* free_list; uint32_t free_count;
};
static const uint32_t ID_BASE = 0x1000, MAX_OBJ = 4096;
static KObj* g_obj;   // allocated at init (large)

static uint32_t obj_new(KType t) {
    for (uint32_t i = 1; i < MAX_OBJ; i++) if (g_obj[i].type == T_FREE) {
        KObj& o = g_obj[i]; __builtin_memset(&o, 0, sizeof o); o.type = t; o.cv.Ptr = nullptr; return ID_BASE + i;
    }
    return 0;
}
static KObj* obj(uint32_t id, KType t) {
    if (id < ID_BASE || id >= ID_BASE + MAX_OBJ) return nullptr;
    KObj* o = &g_obj[id - ID_BASE]; return o->type == t ? o : nullptr;
}
static void obj_free(uint32_t id) { g_obj[id - ID_BASE].type = T_FREE; }

void kernel_init() {
    g_obj = (KObj*)VirtualAlloc(nullptr, sizeof(KObj) * MAX_OBJ, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
}

// ---- threads ----------------------------------------------------------------------
static volatile uint32_t g_next_tid = 0x01000001u;
static uint32_t g_stack_next = 0xD0100000u;
extern uint32_t g_tls_vaddr, g_tls_fsize, g_tls_vsize;

static uint32_t thread_obj_of(uint32_t tid) {  // guest thread id -> kernel object id
    for (uint32_t i = 1; i < MAX_OBJ; i++) if (g_obj[i].type == T_THREAD && g_obj[i].ctx && g_obj[i].ctx->thread_id == tid) return ID_BASE + i;
    return 0;
}
[[noreturn]] static void thread_finish(PPUContext& c, uint64_t val) {
    {
        KLock l;
        uint32_t id = thread_obj_of(c.thread_id);
        if (id) { KObj* o = obj(id, T_THREAD); o->done = true; o->exit_val = val; WakeAllConditionVariable(&o->cv); }
    }
    ExitThread(0);
}
static DWORD WINAPI thread_main(void* p) {
    PPUContext& c = *(PPUContext*)p;
    uint32_t entry = (uint32_t)c.lr;        // entry code address stashed by the creator
    c.lr = 0;
    ppu_call_indirect(c, g_mem, entry);
    thread_finish(c, c.r[3]);
}
static uint32_t make_tls(uint8_t* m) {
    uint32_t blk = rt_guest_alloc(0x30 + g_tls_vsize + 0x100, 0x100);
    __builtin_memset(m + blk, 0, 0x30 + g_tls_vsize);
    __builtin_memcpy(m + blk + 0x30, m + g_tls_vaddr, g_tls_fsize);
    return blk + 0x7030;
}
// sys_ppu_thread_create(u64* thread_id, entry descriptor, u64 arg, prio, stacksize, flags, name)
static void h_thread_create(PPUContext& c, uint8_t* m) {
    uint32_t pid = (uint32_t)c.r[3], desc = (uint32_t)c.r[4], stack = (uint32_t)c.r[7];
    if (stack < 0x4000) stack = 0x4000; stack = (stack + 0xFFFF) & ~0xFFFFu;
    PPUContext* t = (PPUContext*)VirtualAlloc(nullptr, sizeof(PPUContext), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint32_t base;
    { KLock l; base = g_stack_next; g_stack_next += stack + 0x10000; }   // 64 KiB guard gap between stacks
    t->thread_id = __atomic_fetch_add(&g_next_tid, 1, __ATOMIC_SEQ_CST);
    t->r[1] = base + stack - 0x70; t->r[2] = ld32(m, desc + 4); t->r[3] = c.r[5]; t->r[13] = make_tls(m);
    t->lr = ld32(m, desc);
    uint32_t id;
    { KLock l; id = obj_new(T_THREAD); KObj* o = obj(id, T_THREAD); o->ctx = t; o->entry = ld32(m, desc); }
    st64(m, pid, t->thread_id);
    const char* name = c.r[9] ? (const char*)m + (uint32_t)c.r[9] : "?";
    rt_print("[KERNEL] thread "); rt_print_hex(t->thread_id, 8); rt_print(" \""); rt_print(name); rt_print("\" entry ");
    rt_print_hex(ld32(m, desc), 8); rt_print("\n");
    rt_thread_register(t, CreateThread(nullptr, 256u << 20, thread_main, t, 0x10000 /* STACK_SIZE_PARAM_IS_A_RESERVATION */, nullptr));
    c.r[3] = 0;
}
static void h_thread_exit(PPUContext& c, uint8_t*) { thread_finish(c, c.r[3]); }
// A guest context for host-driven callbacks (vblank/flip handlers): own guest stack and TLS.
PPUContext* kernel_new_context(uint32_t stack) {
    PPUContext* t = (PPUContext*)VirtualAlloc(nullptr, sizeof(PPUContext), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint32_t base;
    { KLock l; base = g_stack_next; g_stack_next += stack + 0x10000; }
    t->thread_id = __atomic_fetch_add(&g_next_tid, 1, __ATOMIC_SEQ_CST);
    t->r[1] = base + stack - 0x70; t->r[13] = make_tls(g_mem);
    { KLock l; uint32_t id = obj_new(T_THREAD); KObj* o = obj(id, T_THREAD); o->ctx = t; }
    return t;
}
// Calls the guest function behind descriptor opd with up to two arguments on context c.
void kernel_call_guest(PPUContext& c, uint32_t opd, uint64_t a0, uint64_t a1, uint64_t a2) {
    uint64_t sp = c.r[1], toc = c.r[2], lr = c.lr;
    c.r[2] = ld32(g_mem, opd + 4); c.r[3] = a0; c.r[4] = a1; c.r[5] = a2; c.lr = 0;
    ppu_call_indirect(c, g_mem, ld32(g_mem, opd));
    c.r[1] = sp; c.r[2] = toc; c.lr = lr;
}
static void h_thread_get_id(PPUContext& c, uint8_t* m) { st64(m, (uint32_t)c.r[3], c.thread_id); c.r[3] = 0; }
static volatile uint32_t g_join_caller = 0;
static uint32_t sys_thread_join(uint8_t* m, uint32_t tid, uint32_t pval) {
    KLock l;
    uint32_t id = thread_obj_of(tid); KObj* o = obj(id, T_THREAD); if (!o) return K_ESRCH;
    if (!o->done) { rt_print("[JOIN] tid "); rt_print_hex(g_join_caller, 8); rt_print(" waiting for thread "); rt_print_hex(tid, 8); rt_print("\n"); }
    kwait(&o->cv, 0, [&] { return o->done; });
    if (pval) st64(m, pval, o->exit_val);
    obj_free(id); return K_OK;
}

// ---- mutex / cond -----------------------------------------------------------------------
static uint32_t mutex_lock(uint32_t id, uint32_t tid, uint64_t timeout) {   // call with g_k held
    KObj* o = obj(id, T_MUTEX); if (!o) return K_ESRCH;
    if (o->owner == tid) { if (!o->recursive) return K_EDEADLK; o->count++; return K_OK; }
    if (!kwait(&o->cv, timeout, [&] { return o->owner == 0; })) return K_ETIMEDOUT;
    o->owner = tid; o->count = 1; return K_OK;
}
static uint32_t mutex_unlock(uint32_t id, uint32_t tid) {
    KObj* o = obj(id, T_MUTEX); if (!o) return K_ESRCH;
    if (o->owner != tid) return K_EPERM;
    if (--o->count == 0) { o->owner = 0; WakeAllConditionVariable(&o->cv); }
    return K_OK;
}
static uint32_t cond_wait(uint32_t id, uint32_t tid, uint64_t timeout) {
    KObj* cd = obj(id, T_COND); if (!cd) return K_ESRCH;
    KObj* mx = obj(cd->mutex, T_MUTEX); if (!mx) return K_ESRCH;
    if (mx->owner != tid) return K_EPERM;
    if (cd->nwq >= 64) return K_EBUSY;
    uint32_t saved = mx->count; mx->owner = 0; mx->count = 0; WakeAllConditionVariable(&mx->cv);
    // Each waiter owns a queue slot; a signal marks one existing waiter, so a thread that signals and then
    // waits itself can never consume the wake-up meant for an earlier waiter.
    cd->wq[cd->nwq] = tid; cd->wk[cd->nwq] = 0; cd->nwq++; cd->waiters++;
    auto slot = [&]() -> int { for (uint32_t i = 0; i < cd->nwq; i++) if (cd->wq[i] == tid) return (int)i; return -1; };
    bool ok = kwait(&cd->cv, timeout, [&] { int i = slot(); return i >= 0 && cd->wk[i]; });
    int i = slot();
    if (i >= 0) { for (uint32_t j = (uint32_t)i; j + 1 < cd->nwq; j++) { cd->wq[j] = cd->wq[j + 1]; cd->wk[j] = cd->wk[j + 1]; } cd->nwq--; }
    cd->waiters--;
    kwait(&mx->cv, 0, [&] { return mx->owner == 0; });
    mx->owner = tid; mx->count = saved;
    return ok ? K_OK : K_ETIMEDOUT;
}
static uint32_t cond_signal(uint32_t id, bool all, uint32_t to = 0) {
    KObj* cd = obj(id, T_COND); if (!cd) return K_ESRCH;
    bool any = false;
    for (uint32_t i = 0; i < cd->nwq; i++) {
        if (cd->wk[i]) continue;
        if (to && cd->wq[i] != to) continue;
        cd->wk[i] = 1; any = true;
        if (!all) break;
    }
    if (to && !any) return K_EPERM;
    if (any) WakeAllConditionVariable(&cd->cv);
    return K_OK;
}

// ---- event queues ----------------------------------------------------------------------------
static uint32_t queue_push(uint32_t qid, uint64_t src, uint64_t d1, uint64_t d2, uint64_t d3) {   // g_k held
    KObj* q = obj(qid, T_EQUEUE); if (!q) return K_ESRCH;
    if (q->ev_count >= q->ev_size) return K_EBUSY;
    q->ev[(q->ev_head + q->ev_count++) % 128] = {src, d1, d2, d3};
    WakeAllConditionVariable(&q->cv); return K_OK;
}
uint32_t kernel_queue_push(uint32_t qid, uint64_t src, uint64_t d1, uint64_t d2, uint64_t d3) {
    KLock l; return queue_push(qid, src, d1, d2, d3);
}

uint32_t kernel_queue_by_key(uint64_t key) {
    KLock l;
    for (uint32_t i = 1; i < MAX_OBJ; i++) if (g_obj[i].type == T_EQUEUE && !g_obj[i].destroyed && g_obj[i].key == key) return ID_BASE + i;
    return 0;
}

// ---- timers (one host thread each while running)
static DWORD WINAPI timer_thread(void* p) {
    uint32_t id = (uint32_t)(uintptr_t)p;
    for (;;) {
        uint64_t period;
        { KLock l; KObj* t = obj(id, T_TIMER); if (!t || !t->running) return 0; period = t->period_us; }
        Sleep((DWORD)(period / 1000 ? period / 1000 : 1));
        KLock l; KObj* t = obj(id, T_TIMER); if (!t || !t->running) return 0;
        if (t->queue) queue_push(t->queue, t->name, t->d1, t->d2, ppu_mftb());
        if (!t->period_us) { t->running = false; return 0; }
    }
}

// ---- syscalls ----------------------------------------------------------------------------------
static bool kernel_syscall_(PPUContext& c, uint8_t* m, int n);
bool kernel_syscall(PPUContext& c, uint8_t* m, int n) {
    if (!g_dbg.trace_on) return kernel_syscall_(c, m, n);
    uint64_t t0 = __builtin_ia32_rdtsc(); uint32_t id = (uint32_t)n << 24 | ((uint32_t)c.r[3] & 0xFFFFFF); bool sig = n == 94 || n == 108 || n == 109 || n == 110 || n == 138; if (sig) dbg_tr(g_dbg, c.thread_id, 2, id, t0, t0);
    bool r = kernel_syscall_(c, m, n); uint64_t t1 = __builtin_ia32_rdtsc(); if (t1 - t0 > 100000) dbg_tr(g_dbg, c.thread_id, 1, id, t0, t1); return r;
}
static bool kernel_syscall_(PPUContext& c, uint8_t* m, int n) {
    uint64_t* r = c.r; uint32_t tid = c.thread_id;
    { static volatile int armed = 0, cnt = 0; if (tid == 0x0100001C) armed = 1;
      if (armed && cnt < 400 && (tid == 0x01000017 || tid == 0x0100001C) && n != 141 && n != 43) { cnt++; rt_print("[SC] tid "); rt_print_hex(tid, 8); rt_print(" sc "); rt_print_dec(n); rt_print(" r3 "); rt_print_hex((uint32_t)r[3], 8); rt_print(" r4 "); rt_print_hex((uint32_t)r[4], 8); rt_print(" lr "); rt_print_hex((uint32_t)c.lr, 8); rt_print("\n"); } }
    switch (n) {
    case 41: thread_finish(c, r[3]);
    case 43: rt_yield(); r[3] = 0; return true;                                          // yield
    case 44: g_join_caller = tid; r[3] = sys_thread_join(m, (uint32_t)r[3], (uint32_t)r[4]); return true;
    case 45: case 47: r[3] = 0; return true;                                           // detach, set_priority
    case 48: st32(m, (uint32_t)r[4], 1000); r[3] = 0; return true;                    // get_priority
    case 141: rt_usleep(r[3]); r[3] = 0; return true;              // usleep
    case 142: Sleep((DWORD)(r[3] * 1000)); r[3] = 0; return true;                      // sleep
    }
    KLock l;
    switch (n) {
    // mutex
    case 100: { uint32_t id = obj_new(T_MUTEX); if (!id) { r[3] = K_EAGAIN; return true; }
        obj(id, T_MUTEX)->recursive = ld32(m, (uint32_t)r[4] + 4) == 0x10;
        st32(m, (uint32_t)r[3], id); r[3] = 0; return true; }
    case 101: { KObj* o = obj((uint32_t)r[3], T_MUTEX); if (!o) { r[3] = K_ESRCH; return true; }
        if (o->owner) { r[3] = K_EBUSY; return true; } obj_free((uint32_t)r[3]); r[3] = 0; return true; }
    case 102: r[3] = mutex_lock((uint32_t)r[3], tid, r[4]); return true;
    case 103: { KObj* o = obj((uint32_t)r[3], T_MUTEX); if (!o) { r[3] = K_ESRCH; return true; }
        if (o->owner && o->owner != tid) { r[3] = K_EBUSY; return true; }
        r[3] = mutex_lock((uint32_t)r[3], tid, 0); return true; }
    case 104: r[3] = mutex_unlock((uint32_t)r[3], tid); return true;
    // cond
    case 105: { uint32_t id = obj_new(T_COND); obj(id, T_COND)->mutex = (uint32_t)r[4];
        st32(m, (uint32_t)r[3], id); r[3] = 0; return true; }
    case 106: obj_free((uint32_t)r[3]); r[3] = 0; return true;
    case 107: { static uint32_t watch = 0; if (false) { watch = (uint32_t)r[3]; rt_print("[COND] wait tid "); rt_print_hex(tid, 8); rt_print(" cond "); rt_print_hex(watch, 8); rt_print("\n"); } r[3] = cond_wait((uint32_t)r[3], tid, r[4]); if (false) { rt_print("[COND] wait returned "); rt_print_hex((uint32_t)r[3], 8); rt_print("\n"); } return true; }
    case 108: { uint32_t cid = (uint32_t)r[3]; r[3] = cond_signal(cid, false); if (false) { rt_print("[COND] signal tid "); rt_print_hex(tid, 8); rt_print(" cond "); rt_print_hex(cid, 8); rt_print("\n"); } return true; }
    case 109: { uint32_t cid = (uint32_t)r[3]; r[3] = cond_signal(cid, true); if (false) { rt_print("[COND] signal_all tid "); rt_print_hex(tid, 8); rt_print(" cond "); rt_print_hex(cid, 8); rt_print("\n"); } return true; }
    case 110: r[3] = cond_signal((uint32_t)r[3], false, (uint32_t)r[4]); return true;                  // signal_to
    // semaphore
    case 90: { uint32_t id = obj_new(T_SEMA); KObj* o = obj(id, T_SEMA);
        o->value = (int32_t)r[5]; o->max = (int32_t)r[6]; st32(m, (uint32_t)r[3], id); r[3] = 0; return true; }
    case 91: obj_free((uint32_t)r[3]); r[3] = 0; return true;
    case 92: { KObj* o = obj((uint32_t)r[3], T_SEMA); if (!o) { r[3] = K_ESRCH; return true; }
        if (!kwait(&o->cv, r[4], [&] { return o->value > 0; })) { r[3] = K_ETIMEDOUT; return true; }
        o->value--; r[3] = 0; return true; }
    case 93: { KObj* o = obj((uint32_t)r[3], T_SEMA); if (!o) { r[3] = K_ESRCH; return true; }
        if (o->value <= 0) { r[3] = K_EBUSY; return true; } o->value--; r[3] = 0; return true; }
    case 94: { KObj* o = obj((uint32_t)r[3], T_SEMA); if (!o) { r[3] = K_ESRCH; return true; }
        o->value += (int32_t)r[4]; if (o->max && o->value > o->max) o->value = o->max;
        WakeAllConditionVariable(&o->cv); r[3] = 0; return true; }
    case 114: { KObj* o = obj((uint32_t)r[3], T_SEMA); if (!o) { r[3] = K_ESRCH; return true; }
        st32(m, (uint32_t)r[4], (uint32_t)o->value); r[3] = 0; return true; }
    // event queue
    case 128: { uint32_t id = obj_new(T_EQUEUE); KObj* q = obj(id, T_EQUEUE);
        q->key = r[5]; q->ev_size = (uint32_t)r[6] && (uint32_t)r[6] <= 127 ? (uint32_t)r[6] : 127;
        st32(m, (uint32_t)r[3], id); r[3] = 0; return true; }
    case 129: { KObj* q = obj((uint32_t)r[3], T_EQUEUE); if (!q) { r[3] = K_ESRCH; return true; }
        q->destroyed = true; WakeAllConditionVariable(&q->cv); obj_free((uint32_t)r[3]); r[3] = 0; return true; }
    case 130: case 131: { uint32_t qid = (uint32_t)r[3]; KObj* q = obj(qid, T_EQUEUE); if (!q) { r[3] = K_ESRCH; return true; }
        if (n == 131) {   // tryreceive(queue, event_array*, size, *count)
            uint32_t arr = (uint32_t)r[4], max = (uint32_t)r[5], k = 0;
            while (k < max && q->ev_count) { KEvent e = q->ev[q->ev_head]; q->ev_head = (q->ev_head + 1) % 128; q->ev_count--;
                st64(m, arr + 32 * k, e.src); st64(m, arr + 32 * k + 8, e.d1); st64(m, arr + 32 * k + 16, e.d2); st64(m, arr + 32 * k + 24, e.d3); k++; }
            st32(m, (uint32_t)r[6], k); r[3] = 0; return true;
        }
        bool ok = kwait(&q->cv, r[5], [&] { return q->type != T_EQUEUE || q->destroyed || q->ev_count > 0; });
        if (q->type != T_EQUEUE || q->destroyed) { r[3] = K_ECANCELED; return true; }
        if (!ok) { r[3] = K_ETIMEDOUT; return true; }
        KEvent e = q->ev[q->ev_head]; q->ev_head = (q->ev_head + 1) % 128; q->ev_count--;
        r[3] = 0; r[4] = e.src; r[5] = e.d1; r[6] = e.d2; r[7] = e.d3; return true; }
    case 133: { KObj* q = obj((uint32_t)r[3], T_EQUEUE); if (q) q->ev_count = 0; r[3] = q ? 0 : K_ESRCH; return true; }
    case 134: { uint32_t id = obj_new(T_EPORT); KObj* p = obj(id, T_EPORT);
        p->name = r[5] ? r[5] : (uint64_t)id;   // SYS_EVENT_PORT_NO_NAME -> port id
        st32(m, (uint32_t)r[3], id); r[3] = 0; return true; }
    case 135: obj_free((uint32_t)r[3]); r[3] = 0; return true;
    case 136: { KObj* p = obj((uint32_t)r[3], T_EPORT); if (!p) { r[3] = K_ESRCH; return true; }
        p->queue = (uint32_t)r[4]; r[3] = 0; return true; }
    case 137: { KObj* p = obj((uint32_t)r[3], T_EPORT); if (p) p->queue = 0; r[3] = p ? 0 : K_ESRCH; return true; }
    case 138: { KObj* p = obj((uint32_t)r[3], T_EPORT); if (!p) { r[3] = K_ESRCH; return true; }
        if (!p->queue) { r[3] = 0x80010016u; return true; }   // ENOTCONN
        r[3] = queue_push(p->queue, p->name, r[4], r[5], r[6]); return true; }
    // timers
    case 70: { uint32_t id = obj_new(T_TIMER); st32(m, (uint32_t)r[3], id); r[3] = 0; return true; }
    case 71: { KObj* t = obj((uint32_t)r[3], T_TIMER); if (t) { t->running = false; obj_free((uint32_t)r[3]); } r[3] = 0; return true; }
    case 73: { KObj* t = obj((uint32_t)r[3], T_TIMER); if (!t) { r[3] = K_ESRCH; return true; }
        t->period_us = r[5]; if (!t->running) { t->running = true; CreateThread(nullptr, 1 << 16, timer_thread, (void*)(uintptr_t)r[3], 0, nullptr); }
        r[3] = 0; return true; }
    case 74: { KObj* t = obj((uint32_t)r[3], T_TIMER); if (t) t->running = false; r[3] = 0; return true; }
    case 75: { KObj* t = obj((uint32_t)r[3], T_TIMER); if (!t) { r[3] = K_ESRCH; return true; }
        t->queue = (uint32_t)r[4]; t->name = r[5]; t->d1 = r[6]; t->d2 = r[7]; r[3] = 0; return true; }
    case 76: { KObj* t = obj((uint32_t)r[3], T_TIMER); if (t) t->queue = 0; r[3] = 0; return true; }
    }
    return false;
}

// ---- lwmutex / lwcond (sysPrxForUser) on top of kernel mutex / cond -------------------------------
// sys_lwmutex_t: {u32 owner, u32 waiter, u32 attribute, u32 recursive_count, u32 sleep_queue, u32 pad}
static void h_lwmutex_create(PPUContext& c, uint8_t* m) {
    uint32_t lw = (uint32_t)c.r[3], attr = (uint32_t)c.r[4];
    KLock l; uint32_t id = obj_new(T_MUTEX); obj(id, T_MUTEX)->recursive = ld32(m, attr + 4) == 0x10;
    st32(m, lw, 0xFFFFFFFFu); st32(m, lw + 4, 0); st32(m, lw + 8, ld32(m, attr) | ld32(m, attr + 4));
    st32(m, lw + 12, 0); st32(m, lw + 16, id); st32(m, lw + 20, 0);
    c.r[3] = 0;
}
static void h_lwmutex_destroy(PPUContext& c, uint8_t* m) { KLock l; obj_free(ld32(m, (uint32_t)c.r[3] + 16)); st32(m, (uint32_t)c.r[3] + 16, 0); c.r[3] = 0; }
static void lw_sync(uint8_t* m, uint32_t lw, KObj* o) { st32(m, lw, o->owner ? o->owner : 0xFFFFFFFFu); st32(m, lw + 12, o->count); }
static void h_lwmutex_lock(PPUContext& c, uint8_t* m) {
    uint32_t lw = (uint32_t)c.r[3], id = ld32(m, lw + 16);
    KLock l; uint32_t rc = mutex_lock(id, c.thread_id, c.r[4]);
    if (!rc) lw_sync(m, lw, obj(id, T_MUTEX)); c.r[3] = rc;
}
static void h_lwmutex_trylock(PPUContext& c, uint8_t* m) {
    uint32_t lw = (uint32_t)c.r[3], id = ld32(m, lw + 16);
    KLock l; KObj* o = obj(id, T_MUTEX); if (!o) { c.r[3] = K_ESRCH; return; }
    if (o->owner && o->owner != c.thread_id) { c.r[3] = K_EBUSY; return; }
    uint32_t rc = mutex_lock(id, c.thread_id, 0); if (!rc) lw_sync(m, lw, o); c.r[3] = rc;
}
static void h_lwmutex_unlock(PPUContext& c, uint8_t* m) {
    uint32_t lw = (uint32_t)c.r[3], id = ld32(m, lw + 16);
    KLock l; uint32_t rc = mutex_unlock(id, c.thread_id);
    if (KObj* o = obj(id, T_MUTEX)) lw_sync(m, lw, o); c.r[3] = rc;
}
// sys_lwcond_t: {u32 lwmutex*, u32 queue}
static void h_lwcond_create(PPUContext& c, uint8_t* m) {
    uint32_t lc = (uint32_t)c.r[3], lw = (uint32_t)c.r[4];
    KLock l; uint32_t id = obj_new(T_COND); obj(id, T_COND)->mutex = ld32(m, lw + 16);
    st32(m, lc, lw); st32(m, lc + 4, id); c.r[3] = 0;
}
static void h_lwcond_destroy(PPUContext& c, uint8_t* m) { KLock l; obj_free(ld32(m, (uint32_t)c.r[3] + 4)); c.r[3] = 0; }
static void h_lwcond_wait(PPUContext& c, uint8_t* m) {
    uint32_t lc = (uint32_t)c.r[3], lw = ld32(m, lc);
    KLock l; uint32_t rc = cond_wait(ld32(m, lc + 4), c.thread_id, c.r[4]);
    if (KObj* o = obj(ld32(m, lw + 16), T_MUTEX)) lw_sync(m, lw, o); c.r[3] = rc;
}
static void h_lwcond_signal(PPUContext& c, uint8_t* m) { KLock l; c.r[3] = cond_signal(ld32(m, (uint32_t)c.r[3] + 4), false); }
static void h_lwcond_signal_all(PPUContext& c, uint8_t* m) { KLock l; c.r[3] = cond_signal(ld32(m, (uint32_t)c.r[3] + 4), true); }

// ---- mempool: sys_mempool_create(u32* mempool, chunk, chunk_size, block_size, ralignment)
static void h_mempool_create(PPUContext& c, uint8_t* m) {
    uint32_t chunk = (uint32_t)c.r[4], csize = (uint32_t)c.r[5], bsize = (uint32_t)c.r[6], align = (uint32_t)c.r[7];
    if (align < 8) align = 8; bsize = (bsize + align - 1) & ~(align - 1);
    uint32_t start = (chunk + align - 1) & ~(align - 1), n = bsize ? (chunk + csize - start) / bsize : 0;
    KLock l; uint32_t id = obj_new(T_MEMPOOL); KObj* o = obj(id, T_MEMPOOL);
    o->free_list = (uint32_t*)VirtualAlloc(nullptr, 4 * (n + 1), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    for (uint32_t i = 0; i < n; i++) o->free_list[i] = start + (n - 1 - i) * bsize;
    o->free_count = n;
    st32(m, (uint32_t)c.r[3], id); c.r[3] = 0;
}
static void h_mempool_destroy(PPUContext& c, uint8_t*) { KLock l; obj_free((uint32_t)c.r[3]); c.r[3] = 0; }
static void h_mempool_allocate(PPUContext& c, uint8_t*) {
    KLock l; KObj* o = obj((uint32_t)c.r[3], T_MEMPOOL); if (!o) { c.r[3] = 0; return; }
    kwait(&o->cv, 0, [&] { return o->free_count > 0; });
    c.r[3] = o->free_list[--o->free_count];
}
static void h_mempool_try_allocate(PPUContext& c, uint8_t*) {
    KLock l; KObj* o = obj((uint32_t)c.r[3], T_MEMPOOL);
    c.r[3] = o && o->free_count ? o->free_list[--o->free_count] : 0;
}
static void h_mempool_free(PPUContext& c, uint8_t*) {
    KLock l; KObj* o = obj((uint32_t)c.r[3], T_MEMPOOL); if (!o) { c.r[3] = K_ESRCH; return; }
    o->free_list[o->free_count++] = (uint32_t)c.r[4]; WakeAllConditionVariable(&o->cv); c.r[3] = 0;
}

extern const HleReg g_kernel_handlers[] = {
    {"sys_ppu_thread_create", h_thread_create}, {"sys_ppu_thread_exit", h_thread_exit}, {"sys_ppu_thread_get_id", h_thread_get_id},
    {"sys_lwmutex_create", h_lwmutex_create}, {"sys_lwmutex_destroy", h_lwmutex_destroy}, {"sys_lwmutex_lock", h_lwmutex_lock},
    {"sys_lwmutex_trylock", h_lwmutex_trylock}, {"sys_lwmutex_unlock", h_lwmutex_unlock},
    {"sys_lwcond_create", h_lwcond_create}, {"sys_lwcond_destroy", h_lwcond_destroy}, {"sys_lwcond_wait", h_lwcond_wait},
    {"sys_lwcond_signal", h_lwcond_signal}, {"sys_lwcond_signal_all", h_lwcond_signal_all}, {"sys_lwcond_signal_to", h_lwcond_signal},
    {"sys_mempool_create", h_mempool_create}, {"sys_mempool_destroy", h_mempool_destroy},
    {"sys_mempool_allocate_block", h_mempool_allocate}, {"sys_mempool_try_allocate_block", h_mempool_try_allocate},
    {"sys_mempool_free_block", h_mempool_free},
};
extern const size_t g_kernel_handler_count = sizeof(g_kernel_handlers) / sizeof(g_kernel_handlers[0]);

// A thread that keeps yielding while it waits for another thread (SPU mailbox, RSX get pointer, PPU spin loops): Sleep(0) returns
// at once when nothing else is queued on its core, so with few cores it spins flat out and takes the core from the thread it waits for
// (idea from gt5-recomp: <= 8 logical CPUs -> a 50 us nap on a high-resolution timer).
extern "C" __declspec(dllimport) int WINAPI GetProcessAffinityMask(HANDLE, uint64_t*, uint64_t*);
extern "C" __declspec(dllimport) HANDLE WINAPI GetCurrentProcess();
extern "C" void rt_yield() {
    static int nap = -1;
    if (nap < 0) {
        uint64_t pm = 0, sm = 0; GetProcessAffinityMask(GetCurrentProcess(), &pm, &sm);
        nap = __builtin_popcountll(pm) <= 8;
    }
    if (nap) rt_usleep(50); else Sleep(0);
}
