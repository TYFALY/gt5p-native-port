// ---- custom SPURS workloads (policy modules). Each workload runs its policy module on
// min(maxContention, 5) host "SPU" threads; the SPURS kernel interface the module sees is
// the kernel context at LS 0x100 (spuNum 0x1C8, current workload 0x1DC, exitToKernel 0x1E0,
// selectWorkload 0x1E4), as in the real SPURS kernel.
struct Workload {
    uint32_t spurs, pm, size, wid, min_cnt, max_cnt, name_class, name_inst;
    uint64_t data; uint8_t prio[8];
    volatile int ready, contention;
    volatile bool used, shutdown;
    int nthreads; uint64_t runs;
};
static Workload g_wkl[16];
static int g_trace_wkl = 6;
static inline int wkl_ready(const Workload& w) { return __atomic_load_n(g_mem + w.spurs + w.wid, __ATOMIC_ACQUIRE); }
enum : uint32_t { LS_KCTX = 0x100, LS_EXIT = 0x800, LS_SELECT = 0x810, LS_PM = 0xA00, WKL_SYS = 0x20 };
struct WklSpu { Workload* w; int num; SPUThread* t; };
static WklSpu* g_wspu[64]; static int g_nwspu;

extern "C" void spu_idle_poll(SPUThread& t); extern "C" void spu_watch(SPUThread& t, uint32_t ea, uint32_t size);
static bool wkl_stop(SPUThread& t, uint32_t code) {
    WklSpu& s = *(WklSpu*)t.user;
    if (code == 0x3FF1) {   // selectWorkload(isPoll)
        if (t.poll >= 200) spu_watch(t, s.w->spurs, 128);
        spu_idle_poll(t);
        Workload& w = *s.w;   // lock-free: polled by every running SPU
        bool keep = !w.shutdown && wkl_ready(w) >= w.contention;
        t.gpr[3].w[3] = keep ? w.wid : WKL_SYS;
        return true;
    }
    return false;
}

static void wkl_intr_mbox(SPUThread& t, uint32_t v) {
    rt_print("[SPURS] workload interrupt mailbox "); rt_print_hex(v, 8); rt_print(" mbox "); rt_print_hex(t.out_mbox, 8); rt_print("\n");
    t.out_mbox_valid = false; t.in_mbox[0] = 0; t.in_mbox_count = 1;
}

void rt_thread_name(const char*);
static DWORD WINAPI wkl_thread(void* arg) {
    rt_thread_name("gt-spu");
    WklSpu& s = *(WklSpu*)arg;
    Workload& w = *s.w;
    uint8_t* m = g_mem;
    uint8_t* ls = (uint8_t*)VirtualAlloc(nullptr, LS_TOP + 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    SPUThread& t = *(SPUThread*)VirtualAlloc(nullptr, sizeof(SPUThread), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    s.t = &t;
    for (;;) {
        {
            SLock l;
            while (!w.shutdown && !(wkl_ready(w) > w.contention && w.contention < (int)w.max_cnt))
                SleepConditionVariableSRW(&g_scv, &g_sl, 1, 0);
            if (w.shutdown) break;
            w.contention++; atom_lock(); m[w.spurs + 0x20 + w.wid] = (uint8_t)w.contention; ++*line_ver(w.spurs); atom_unlock();
        }
        __builtin_memset(ls, 0, LS_TOP);
        __builtin_memcpy(ls + LS_PM, m + w.pm, w.size);
        uint8_t* k = ls + LS_KCTX;
        wbe32(k + 0xC0, 0); wbe32(k + 0xC4, w.spurs); wbe32(k + 0xC8, s.num); wbe32(k + 0xCC, 31);
        wbe32(k + 0xD0, 0); wbe32(k + 0xD4, w.pm); wbe32(k + 0xD8, w.wid); wbe32(k + 0xDC, w.wid);
        wbe32(k + 0xE0, LS_EXIT); wbe32(k + 0xE4, LS_SELECT);
        wbe32(ls + LS_EXIT, 0x00003FF0);
        wbe32(ls + LS_SELECT, 0x00003FF1); wbe32(ls + LS_SELECT + 4, 0x35000000);   // stop; bi $r0
        spu_init_thread(t);
        t.ls = ls; t.on_stop = wkl_stop; t.on_intr_mbox = wkl_intr_mbox; t.user = &s; t.id = 0x100 + w.wid * 8 + s.num;
        t.gpr[0].w[3] = LS_EXIT;
        t.gpr[1].w[3] = 0x3FFB0;
        t.gpr[3].w[3] = LS_KCTX;
        t.gpr[4].d[1] = w.data;
        t.gpr[5].w[3] = 0;
        t.pc = LS_PM;
        uint64_t tr0 = __builtin_ia32_rdtsc(); uint32_t code = spu_run(t); dbg_tr(g_dbg, 0xA0000000u | t.id, 7, w.pm, tr0, __builtin_ia32_rdtsc());
        bool trace = false;
        { SLock l; w.contention--; atom_lock(); m[w.spurs + 0x20 + w.wid] = (uint8_t)w.contention; ++*line_ver(w.spurs); atom_unlock(); w.runs++; if (g_trace_wkl > 0) { g_trace_wkl--; trace = true; } if (w.shutdown) WakeAllConditionVariable(&g_scv); }
        if (trace || code != 0x3FF0) {
            rt_print("[SPURS] workload "); rt_print_dec(w.wid); rt_print(" spu "); rt_print_dec(s.num);
            rt_print(" policy module exited, code "); rt_print_hex(code, 4); rt_print(" pc "); rt_print_hex(t.pc, 5);
            rt_print(", "); rt_print_dec(t.insn_count); rt_print(" instructions\n");
        }
        if (code != 0x3FF0) break;
        Sleep(0);
    }
    return 0;
}

static Workload* wkl_get(uint32_t spurs, uint32_t wid) {
    if (wid >= 16 || !g_wkl[wid].used || g_wkl[wid].spurs != spurs) return nullptr;
    return &g_wkl[wid];
}
static void h_WorkloadAttributeInitialize(PPUContext& c, uint8_t* m) {
    uint32_t a = (uint32_t)c.r[3];
    __builtin_memset(m + a, 0, 0x200);
    wbe32(m + a + 0, (uint32_t)c.r[4]); wbe32(m + a + 4, (uint32_t)c.r[5]);
    wbe32(m + a + 8, (uint32_t)c.r[6]); wbe32(m + a + 12, (uint32_t)c.r[7]);
    *(uint64_t*)(m + a + 16) = __builtin_bswap64(c.r[8]);
    if ((uint32_t)c.r[9]) __builtin_memcpy(m + a + 24, m + (uint32_t)c.r[9], 8);
    wbe32(m + a + 32, (uint32_t)c.r[10]);
    wbe32(m + a + 36, be32(m + (uint32_t)c.r[1] + 0x74));
    c.r[3] = 0;
}
static void h_WorkloadAttributeSetName(PPUContext& c, uint8_t* m) {
    uint32_t a = (uint32_t)c.r[3];
    wbe32(m + a + 40, (uint32_t)c.r[4]); wbe32(m + a + 44, (uint32_t)c.r[5]);
    c.r[3] = 0;
}
static void h_AddWorkloadWithAttribute(PPUContext& c, uint8_t* m) {
    uint32_t spurs = (uint32_t)c.r[3], pwid = (uint32_t)c.r[4], a = (uint32_t)c.r[5];
    int nt;
    Workload* w;
    {
        SLock l;
        if (!g_spu_ready) { spu_tables_init(); g_spu_ready = true; }
        uint32_t wid = 0;
        while (wid < 16 && g_wkl[wid].used) wid++;
        if (wid == 16) { c.r[3] = 0x80410801; return; }   // CELL_SPURS_POLICY_MODULE_ERROR_AGAIN
        w = &g_wkl[wid];
        __builtin_memset((void*)w, 0, sizeof(*w));
        w->used = true; w->spurs = spurs; w->wid = wid;
        w->pm = be32(m + a + 8); w->size = be32(m + a + 12);
        w->data = __builtin_bswap64(*(uint64_t*)(m + a + 16));
        __builtin_memcpy(w->prio, m + a + 24, 8);
        w->min_cnt = be32(m + a + 32); w->max_cnt = be32(m + a + 36);
        w->name_class = be32(m + a + 40); w->name_inst = be32(m + a + 44);
        if (w->size == 0 || w->size > LS_TOP - LS_PM - 0x1000) w->size = 0x10000;
        nt = (int)(w->max_cnt < 5 ? w->max_cnt : 5);
        if (nt < 1) nt = 1;
        w->nthreads = nt;
        wbe32(m + pwid, wid);
        m[spurs + wid] = 0; m[spurs + 0x20 + wid] = 0; m[spurs + 0x40 + wid] = (uint8_t)w->min_cnt;
        m[spurs + 0x50 + wid] = (uint8_t)w->max_cnt; m[spurs + 0x80 + wid] = 2;
    }
    rt_print("[SPURS] workload "); rt_print_dec(w->wid); rt_print(" pm "); rt_print_hex(w->pm, 8);
    rt_print(" size "); rt_print_hex(w->size, 5); rt_print(" data "); rt_print_hex(w->data, 16);
    rt_print(" contention "); rt_print_dec(w->min_cnt); rt_print(".."); rt_print_dec(w->max_cnt); rt_print("\n");
    for (int i = 0; i < nt; i++) {
        WklSpu* s = (WklSpu*)VirtualAlloc(nullptr, sizeof(WklSpu), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        s->w = w; s->num = i; g_wspu[g_nwspu++ & 63] = s;
        CreateThread(nullptr, 1 << 20, wkl_thread, s, 0, nullptr);
    }
    c.r[3] = 0;
}
static void h_GetWorkloadInfo(PPUContext& c, uint8_t* m) {
    SLock l;
    Workload* w = wkl_get((uint32_t)c.r[3], (uint32_t)c.r[4]);
    if (!w) { c.r[3] = 0x80410805; return; }   // SRCH
    uint8_t* i = m + (uint32_t)c.r[5];
    __builtin_memset(i, 0, 48);
    *(uint64_t*)i = __builtin_bswap64(w->data);
    __builtin_memcpy(i + 8, w->prio, 8);
    wbe32(i + 16, w->pm); wbe32(i + 20, w->size); wbe32(i + 24, w->name_class); wbe32(i + 28, w->name_inst);
    i[32] = (uint8_t)w->contention; i[33] = (uint8_t)w->min_cnt; i[34] = (uint8_t)w->max_cnt;
    i[35] = (uint8_t)wkl_ready(*w);
    c.r[3] = 0;
}
static void h_ReadyCountStore(PPUContext& c, uint8_t* m) {
    Workload* w = wkl_get((uint32_t)c.r[3], (uint32_t)c.r[4]);
    if (!w) { c.r[3] = 0x80410805; return; }
    uint32_t v = (uint32_t)c.r[5]; atom_lock(); __atomic_store_n(m + w->spurs + w->wid, (uint8_t)(v > 255 ? 255 : v), __ATOMIC_RELEASE); ++*line_ver(w->spurs); atom_unlock();
    { static uint32_t seen[64][3]; static int ns; uint32_t sp = (uint32_t)c.r[1], bc = ld32(m, sp + 4), l1 = ld32(m, bc + 20), bc2 = ld32(m, bc + 4), l2 = ld32(m, bc2 + 20);
      bool f = false; for (int k = 0; k < ns; k++) if (seen[k][0] == w->wid && seen[k][1] == l1 && seen[k][2] == l2) f = true;
      if (!f && ns < 64) { seen[ns][0] = w->wid; seen[ns][1] = l1; seen[ns][2] = l2; ns++;
        rt_print("[RCS] wid "); rt_print_dec(w->wid); rt_print(" v "); rt_print_dec(v); rt_print(" lr "); rt_print_hex((uint32_t)c.lr, 8);
        rt_print(" <- "); rt_print_hex(l1, 8); rt_print(" <- "); rt_print_hex(l2, 8); rt_print("\n"); } }
    if (v) { WakeAllConditionVariable(&g_scv); }
    c.r[3] = 0;
}
static void h_RequestIdleSpu(PPUContext& c, uint8_t* m) { c.r[3] = 0; }
static void h_ShutdownWorkload(PPUContext& c, uint8_t* m) {
    SLock l;
    Workload* w = wkl_get((uint32_t)c.r[3], (uint32_t)c.r[4]);
    if (!w) { c.r[3] = 0x80410805; return; }
    w->shutdown = true;
    WakeAllConditionVariable(&g_scv);
    c.r[3] = 0;
}
static void h_WaitForWorkloadShutdown(PPUContext& c, uint8_t* m) {
    SLock l;
    Workload* w = wkl_get((uint32_t)c.r[3], (uint32_t)c.r[4]);
    if (!w) { c.r[3] = 0x80410805; return; }
    while (w->contention > 0) SleepConditionVariableSRW(&g_scv, &g_sl, 100, 0);
    c.r[3] = 0;
}
static void h_RemoveWorkload(PPUContext& c, uint8_t* m) {
    SLock l;
    Workload* w = wkl_get((uint32_t)c.r[3], (uint32_t)c.r[4]);
    if (!w) { c.r[3] = 0x80410805; return; }
    w->shutdown = true;   // threads exit; the slot stays reserved so a late thread never sees a new workload
    WakeAllConditionVariable(&g_scv);
    c.r[3] = 0;
}

extern "C" void spurs_dump() {
    for (int i = 0; i < g_nwspu; i++) {
        WklSpu* s = g_wspu[i]; SPUThread* t = s->t;
        rt_print("  wkl "); rt_print_dec(s->w->wid); rt_print(" spu "); rt_print_dec(s->num);
        rt_print(" ready "); rt_print_dec(wkl_ready(*s->w)); rt_print(" runs "); rt_print_dec(s->w->runs);
        if (t) {
            rt_print(" pc "); rt_print_hex(t->pc, 5); rt_print(" insns "); rt_print_dec(t->insn_count);
            rt_print(" lr "); rt_print_hex(t->gpr[0].w[3], 5); rt_print(" r3 "); rt_print_hex(t->gpr[3].w[3], 8);
            if (t->ls && t->insn_count > 1000000) {   // dump the local store of busy SPUs: ls_w<wid>_<num>.bin
                char nm[24] = "ls_w0_0.bin"; nm[4] = '0' + s->w->wid % 10; nm[6] = '0' + s->num % 10;
                HANDLE h = CreateFileA(nm, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
                DWORD wr; WriteFile(h, t->ls, LS_TOP, &wr, nullptr); CloseHandle(h);
            }
        }
        rt_print("\n");
    }
    for (int i = 0; i < g_nchains; i++) {
        rt_print("  chain "); rt_print_hex(g_chains[i].ea, 8); rt_print(" running "); rt_print_dec(g_chains[i].running);
        rt_print(" jobs "); rt_print_dec(g_chains[i].jobs_run); rt_print("\n");
    }
}
