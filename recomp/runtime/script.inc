// Script channel (debug): every call the game's menu scripts make into the engine passes one indirect call (lr 0x007E7370 methods, 0x007E6B68 functions).
// 'script on' records them with their arguments as text; tools/gt5.py adds the method names. Included by runtime.cpp.
struct ScEv { uint32_t fn, self, argc, tid, flip, arg[6]; char name[32], cls[32], s[6][64]; };
static const uint32_t SC_N = 1u << 14; static ScEv* g_scev; static volatile uint32_t g_scn; volatile uint32_t g_script_on; static volatile uint32_t g_sctid;
extern void kernel_call_guest(PPUContext& c, uint32_t opd, uint64_t a0, uint64_t a1, uint64_t a2);
// The tools (gt5.py, jump.py, spawn.py) name game functions by their v01.00 address. On v03.00 the channel translates, both ways (NOTES bx).
extern bool g_v1;
static const uint32_t SC_MAP[][2] = {
    {0x000CAD50u, 0x00165E40u},   // startPage
    {0x000CB5E0u, 0x00163F18u},   // pushPage
    {0x000C1A18u, 0x001624C0u},   // closePage
    {0x0002BCF8u, 0x0001B9E8u},   // execCommand
    {0x004BBFC0u, 0x0050E6C0u},   // getCourseLabel
    {0x0042EC78u, 0x00573798u},
    {0x0043A270u, 0x005799E0u},   // getCarCode
    {0x0043B600u, 0x00580EC0u},   // isVacant
    {0x00219C28u, 0x001EF6E0u},   // getItemWidget
    {0x007E7370u, 0x00A71A40u},   // return address of a method call
    {0x007E6B68u, 0x00A72130u},   // return address of a function call
    {0x00A11BF8u, 0x00C26BC8u},   // std::string from text
    {0x008678B0u, 0x009B69A0u},   // string object
};
static uint32_t sc_here(uint32_t a) { if (!g_v1) for (auto& e : SC_MAP) if (e[0] == a) return e[1]; return a; }
static uint32_t sc_v1name(uint32_t a) { if (!g_v1) for (auto& e : SC_MAP) if (e[1] == a) return e[0]; return a; }
static bool sc_ptr(uint32_t p) { return p >= 0x10000 && p < 0xE0000000u && !(p & 3); }
// text of a script object: virtual +0xC (toString) returns a std::string {?, buf[16] | ptr, len, cap}
static void sc_text(PPUContext& c, uint8_t* m, uint32_t obj, char* out, uint32_t cap) {
    out[0] = 0; if (!sc_ptr(obj)) return; uint32_t vt = ld32(m, obj); if (vt < 0x00F00000u || vt >= (g_v1 ? 0x01100000u : 0x01400000u)) return; uint32_t opd = ld32(m, vt + 0xC); if (!sc_ptr(opd)) return;
    PPUContext s = c; uint32_t buf = (uint32_t)c.r[1] - 0x400; c.r[1] = buf - 0x200; st64(m, (uint32_t)c.r[1], c.r[1] + 0x600);
    for (int i = 0; i < 32; i += 4) st32(m, buf + i, 0);
    kernel_call_guest(c, opd, buf, obj, 0);
    uint32_t len = ld32(m, buf + 0x14), cp = ld32(m, buf + 0x18), p = cp > 15 ? ld32(m, buf + 4) : buf + 4, i = 0; if (cp >= len && (cp <= 15 || sc_ptr(p) || p > 0x10000)) for (; i < len && i + 1 < cap; i++) { char ch = (char)m[p + i]; out[i] = ch < 32 ? '.' : ch; }
    out[i] = 0; bool rv = c.res_valid; c = s; (void)rv; c.res_valid = false;   // the string itself leaks (debug only)
}
// requests from the debug pipe, run on the script thread just before one of its own engine calls
static struct { volatile uint32_t st, late; uint32_t kind, fn, self, meth, argc, ret; struct { char ty; uint32_t v; char s[200]; } a[6]; char s[1024]; } g_scq;   // st: 1 waiting 2 done; kind: 0 call, 1 text of a[0]
static char g_scpname[128];   // name of the page on screen
static uint32_t g_scstack[16], g_scdepth, g_scprev; static volatile uint32_t g_scpage, g_scpvt, g_scctx, g_scface; static volatile uint64_t g_sctrack;   // g_scctx: MRenderContext of the last startPage / pushPage; g_scface: 3D scene of the last execCommand; g_sctrack: course code the next getCourseLabel call is switched to
static bool sc_guest(PPUContext& c, uint8_t* m, uint32_t fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {   // call a game function with the table pointer (r2) of its descriptor
    PPUFunc f = rt_lookup(fn); uint32_t o = g_v1 ? 0x00F8D158u : 0x01291FF0u, e = o + (g_v1 ? 74840u : 82832u) * 8; while (o < e && ld32(m, o) != fn) o += 8; if (!f || o >= e) return false;
    uint64_t sp = c.r[1]; c.r[2] = ld32(m, o + 4); c.r[3] = a0; c.r[4] = a1; c.r[5] = a2; c.r[6] = a3; c.lr = 0; f(c, m); c.r[1] = sp; return true;
}
static void sc_run(PPUContext& c, uint8_t* m) {
    if (g_scq.st != 1) return; static volatile uint32_t in; if (in) return; in = 1;
    PPUContext s = c; g_scq.s[0] = 0; g_scq.ret = 0;
    if (g_scq.kind == 1) sc_text(c, m, g_scq.a[0].v, g_scq.s, sizeof g_scq.s);
    else {
        uint32_t b = (uint32_t)c.r[1] - 0x800; c.r[1] = b - 0x200; st64(m, (uint32_t)c.r[1], c.r[1] + 0xA00); st32(m, b, 0); st32(m, b + 4, g_scq.self);
        for (uint32_t i = 0; i < 6; i++) { uint32_t h = b + 16 + 4 * i; auto& q = g_scq.a[i]; st32(m, h, q.ty == 'o' ? q.v : 0);
            if (q.ty == 'i' && g_v1) sc_guest(c, m, 0x0081ADB8u, h, (uint64_t)(int64_t)(int32_t)q.v, 0, 0);
            else if (q.ty == 'i') { uint32_t o = b + 0x380 + 32 * i; for (int k = 0; k < 32; k += 4) st32(m, o + k, 0);   // v03.00: an integer object as read from the game: table, counts (never to reach 0), value at +0x1C
                st32(m, o, 0x01252E30u); st32(m, o + 4, 0x1000); st32(m, o + 8, 0x1000); st32(m, o + 0x1C, q.v); st32(m, h, o); }          // integer object
            if (q.ty == 's') { uint32_t t = b + 0x100, str = b + 0x300, k = 0; do m[t + k] = (uint8_t)q.s[k]; while (q.s[k++]); sc_guest(c, m, sc_here(0x00A11BF8u), str, t, 0, 0); sc_guest(c, m, sc_here(0x008678B0u), h, str, 0, 0); } }   // std::string, then string object
        if (g_scq.fn == sc_here(0x000CAD50u) && g_scq.argc) g_scpage = g_scq.a[0].v;
        if (g_scq.meth) sc_guest(c, m, g_scq.fn, b, b + 4, g_scq.argc, b + 16); else sc_guest(c, m, g_scq.fn, b, g_scq.argc, b + 16, 0);
        g_scq.ret = ld32(m, b); if (g_scq.ret) sc_text(c, m, g_scq.ret, g_scq.s, sizeof g_scq.s); }
    c = s; c.res_valid = false; g_scq.st = 2; in = 0;
}
static uint32_t g_scf[64], g_scfn;   // record only these functions (none = all)
static volatile uint32_t g_screc;
static void sc_event(PPUContext& c, uint8_t* m, uint32_t here) {
    const uint32_t fn = sc_v1name(here);
    if (fn == 0x000CAD50u || fn == 0x000CB5E0u) { g_scctx = ld32(m, (uint32_t)c.r[4]); g_sctid = c.thread_id; g_scpage = ld32(m, (uint32_t)c.r[6]); if (g_scpage) g_scpvt = ld32(m, g_scpage); }
    if (fn == 0x000CB5E0u && g_scdepth < 16) g_scstack[g_scdepth++] = g_scprev; else if (fn == 0x000CAD50u) g_scdepth = 0; else if (fn == 0x000C1A18u && g_scdepth) g_scpage = g_scstack[--g_scdepth];
    if (fn == 0x000CB5E0u && g_scpage && g_scpage != g_scprev) { char t[128]; sc_text(c, m, g_scpage, t, sizeof t);   // the download gadget lies over whatever page is up (seen on v03.00): the page stays that one
        for (const char* q = t; *q; q++) { const char* k = "DLSGadgetRoot"; int i = 0; while (k[i] && q[i] == k[i]) i++; if (!k[i]) { g_scpage = g_scprev; if (g_scdepth) g_scdepth--; break; } } }
    g_scprev = g_scpage;
    static uint32_t named; if (g_scpage && g_scpage != named) { named = g_scpage; char t[128]; sc_text(c, m, named, t, sizeof t); for (int i = 0; i < 128; i++) g_scpname[i] = t[i]; }   // taken here, on the script thread: asking from the pad thread while a page is being built is a pure virtual call = abort()
    if (fn == 0x0002BCF8u) g_scface = ld32(m, (uint32_t)c.r[4]);
    if (g_sctrack && fn == 0x004BBFC0u && c.r[4] == 1) { uint32_t o = ld32(m, (uint32_t)c.r[5]); if (sc_ptr(o) && ld32(m, o + 0x18) == 0x22) st64(m, o + 0x18, g_sctrack); }   // the tiles' own Long objects, so the race page gets the same code; every tile, as the list also draws neighbours
    if (fn == 0x000CAD50u && !(g_scpname[0] && g_sctrack == 0)) { const char* k = "CourseSelect"; bool cs = false; for (const char* q = g_scpname; *q && !cs; q++) { int i = 0; while (k[i] && q[i] == k[i]) i++; cs = !k[i]; } if (!cs) g_sctrack = 0; }   // the race page has opened
    if (g_scq.st == 1 && (g_scq.late || !g_scpage) && c.thread_id == g_sctid) sc_run(c, m);   // inside a script call: only when the per-frame point (sc_frame) does not come by
    if (!g_screc) return;
    if (g_scfn) { uint32_t i = 0; while (i < g_scfn && g_scf[i] != fn) i++; if (i == g_scfn) return; }
    static volatile uint32_t busy; if (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) return;
    bool meth = (uint32_t)c.lr == sc_here(0x007E7370u); uint32_t n = g_scn;
    if (g_scev && n < SC_N) {
        ScEv& e = g_scev[n]; e.fn = fn; e.self = meth ? ld32(m, (uint32_t)c.r[4]) : 0; e.argc = (uint32_t)(meth ? c.r[5] : c.r[4]); e.tid = c.thread_id; e.flip = g_dbg.flips; uint32_t av = (uint32_t)(meth ? c.r[6] : c.r[5]);
        e.name[0] = e.cls[0] = 0;
        if (meth) { uint32_t q = ld32(m, (uint32_t)c.r[28] + 0xC); if (sc_ptr(q)) { uint32_t cp = ld32(m, q + 0x1C), t = cp > 15 ? ld32(m, q + 8) : q + 8, k = 0; for (; k < 31 && m[t + k] > 32; k++) e.name[k] = (char)m[t + k]; e.name[k] = 0; } sc_text(c, m, e.self, e.cls, 32); }
        for (uint32_t i = 0; i < 6; i++) { e.arg[i] = 0; e.s[i][0] = 0; if (i < e.argc && sc_ptr(av)) { e.arg[i] = ld32(m, av + 4 * i); sc_text(c, m, e.arg[i], e.s[i], 64); } }
        g_scn = n + 1;
    }
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}
void rt_script_frame(PPUContext& c, uint8_t* m) { if (g_scq.st == 1 && c.thread_id == g_sctid) sc_run(c, m); }   // called at the start of 0012D3F0 (build.sh patches the call in): once per frame, between scripts, menus and dialogs alike
static uint32_t g_idl[96][3], g_idn;   // (return address, target, count) of the indirect calls the script thread makes: "script idle" on a still page lists the per-frame ones
static void sc_frame(PPUContext& c, uint8_t* m, uint32_t fn) {
    if (!g_screc) return; uint32_t lr = (uint32_t)c.lr; for (uint32_t i = 0; i < g_idn; i++) if (g_idl[i][0] == lr && g_idl[i][1] == fn) { g_idl[i][2]++; return; } if (g_idn < 96) { g_idl[g_idn][0] = lr; g_idl[g_idn][1] = fn; g_idl[g_idn++][2] = 1; } }
void rt_script_poll(PPUContext& c, uint8_t* m) { if (g_scq.st == 1 && g_scq.late > 1 && (g_scq.kind == 1 || (g_scq.fn != sc_here(0x000CAD50u) && g_scq.fn != sc_here(0x000CB5E0u) && g_scq.fn != sc_here(0x000C1A18u)))) sc_run(c, m); }   // pad thread, last resort (in a race no menu script runs): never for page starts, which need the script thread's context
static int sc_cmd(const char* a, char* o, int cap) {   // on | off | dump
    int n = 0; auto put = [&](const char* s) { while (*s && n + 1 < cap) o[n++] = *s++; }; auto hex = [&](uint32_t v) { char b[9]; for (int i = 0; i < 8; i++) b[i] = "0123456789abcdef"[v >> (28 - 4 * i) & 15]; b[8] = 0; put(b); };
    if (a[0] == 'i') { for (uint32_t i = 0; i < g_idn; i++) { hex(g_idl[i][0]); put(" "); hex(g_idl[i][1]); put(" "); hex(g_idl[i][2]); put("\n"); } g_idn = 0; return n; }
    if (a[0] == 'o' && a[1] == 'n') { if (!g_scev) g_scev = (ScEv*)VirtualAlloc(nullptr, sizeof(ScEv) * SC_N, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); g_screc = 0; g_scn = 0; g_scfn = 0;
        for (const char* p = a + 2; *p && g_scfn < 64;) { while (*p == ' ') p++; uint32_t v = 0; bool any = false; for (; *p && *p != ' '; p++) { char h = *p | 32; v = v << 4 | (uint32_t)(h >= 'a' ? h - 'a' + 10 : h - '0'); any = true; } if (any) g_scf[g_scfn++] = v; }
        g_screc = 1; put("recording\n"); }
    else if (a[0] == 'o') { g_screc = 0; put("off\n"); }
    else if (a[0] == 'c' || a[0] == 't') {   // call FN SELF|ctx|scene|- [args] | text OBJ     args: hex object, i<decimal>, s<text, %20 = space>;  self '-' = plain function, 'ctx' = the render context
        const char* p = a; auto tok = [&](char* o, int cp) { while (*p == ' ') p++; int k = 0; while (*p && *p != ' ') { if (k + 1 < cp) o[k++] = *p; p++; } o[k] = 0; return k > 0; };
        auto hx = [](const char* t) { uint32_t v = 0; for (; *t; t++) { char h = *t | 32; v = v << 4 | (uint32_t)(h >= 'a' ? h - 'a' + 10 : h - '0'); } return v; }; static char t[220]; tok(t, 220);
        for (auto& q : g_scq.a) { q.ty = 'o'; q.v = 0; }
        if (a[0] == 't') { g_scq.kind = 1; tok(t, 220); g_scq.a[0].v = hx(t); }
        else { g_scq.kind = 0; tok(t, 220); g_scq.fn = sc_here(hx(t)); tok(t, 220); g_scq.meth = t[0] != '-'; g_scq.self = t[0] == '-' ? 0 : t[1] == 't' ? g_scctx : t[0] == 's' ? g_scface : hx(t); g_scq.argc = 0;
            while (g_scq.argc < 6 && tok(t, 220)) { auto& q = g_scq.a[g_scq.argc++];
                if (t[0] == 'i') { q.ty = 'i'; bool ng = t[1] == '-'; uint32_t v = 0; for (char* d = t + 1 + ng; *d; d++) v = v * 10 + (uint32_t)(*d - '0'); q.v = ng ? 0u - v : v; }
                else if (t[0] == 's') { q.ty = 's'; int k = 0; for (char* d = t + 1; *d && k < 199; d++) { if (d[0] == '%' && d[1] && d[2]) { char h[3] = {d[1], d[2], 0}; q.s[k++] = (char)hx(h); d += 2; } else q.s[k++] = *d; } q.s[k] = 0; }
                else q.v = hx(t); } }
        g_scq.late = 0; g_scq.st = 1; for (int i = 0; i < 6000 && g_scq.st == 1; i++) { Sleep(1); if (i == 400) g_scq.late = 1; if (i == 600) g_scq.late = 2; if (g_scq.kind == 0 && i > 1500 && i % 400 == 60) { static const uint8_t k[4] = {0x01, 0x10, 0x20, 0x40}; g_dbg.pad_d1 = k[i / 400 & 3]; g_dbg.pad_d2 = 0; g_dbg.pad_sticks_on = 0; g_dbg.pad_until = g_dbg.flips + 5; } }   // an idle menu runs no script: Select, then the d-pad wake it
        if (g_scq.st == 1) { g_scq.st = 0; put("error: the script thread made no call in 6 s\n"); } else { hex(g_scq.ret); put(" "); put(g_scq.s); put("\n"); } }
    else if (a[0] == 'k') { uint64_t v = 0; const char* p = a + 1; while (*p && *p != ' ') p++; while (*p == ' ') p++; for (; *p >= '0' && *p <= '9'; p++) v = v * 10 + (uint64_t)(*p - '0'); g_sctrack = v; put("next chosen track replaced\n"); }   // ktrack CODE
    else if (a[0] == 'v') put(g_v1 ? "v1\n" : "v3\n");   // which program the addresses are from
    else if (a[0] == 'w') { put("context "); hex(g_scctx); put(" thread "); hex(g_sctid); put(" page "); hex(g_scpage); put(" vtable "); hex(g_scpvt); put(" "); put(g_scpname[0] ? g_scpname : "-"); put("\n"); }
    else for (uint32_t i = 0, k = g_scn; i < k && n + 700 < cap; i++) { ScEv& e = g_scev[i]; hex(e.flip); put(" "); hex(e.tid); put(" "); hex(e.fn); put(" "); hex(e.self); put(" "); put(e.name[0] ? e.name : "-"); put(" "); put(e.cls);
        for (uint32_t j = 0; j < e.argc && j < 6; j++) { put("\t"); hex(e.arg[j]); put("="); put(e.s[j]); } put("\n"); }
    if (n < cap) o[n] = 0; return n;
}
