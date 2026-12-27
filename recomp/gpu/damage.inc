// Dents and scratches (--crashes). runtime/crash.inc keeps the damage of every race car (g_fx->cars) and where the cars are in the last views (g_fx->view); a draw belongs to the car
// nearest to the origin of its matrix. The body is bent in the vertex program (all its parts share one place on the car, metres: x right, y up, -z front), creases and scratches come
// on top in the paint (damage2.hlsl). Included by gpu.cpp before the draw function; the shader text (damage.hlsl) is part of both programs; register b3 is empty for everything without damage.
static ID3D11Buffer* g_dmgcb; static uint32_t g_dmg_n; static bool dmg_any() { return g_fx && g_fx->crash; }
// The programs with dents and scratches are separate and built when the first damaged car needs them (its normal ones draw it until then): undamaged cars keep their
// programs, so nothing costs time without damage and every shader already in the cache stays valid.
static void dmg_programs(VSEntry* v, PSEntry* p, const FPIns* fp, int nfp) {
    struct NoWait { NoWait() { g_nowait = true; } ~NoWait() { g_nowait = false; } } nw;
    if (!v->dtry && v->src) { v->dtry = true; std::string t(v->src); auto rep = [&](const char* a, const char* b) { size_t i = t.find(a); if (i == std::string::npos) return false; t.replace(i, strlen(a), b); return true; };
        const std::string m = std::string(DMG_SRC) + "VO main(VI IN) {\n const float3 p00 = IN.i0.xyz; IN.i0.xyz = dm_bend(p00);\n";
        if (rep("VO main(VI IN) {\n", m.c_str()) && rep("{ O.f7.w = IN.i0.x; O.f8.w = IN.i0.y; O.f9.w = IN.i0.z; }\n", "{ O.f7.w = p00.x; O.f8.w = p00.y; O.f9.w = p00.z; }\n O.pos.z += vscl.z * dm_front(p00, p.w);\n"))
            if (ID3DBlob* c = compile(t.data(), t.size(), "vs_5_0", (void* volatile*)&v->dvs)) { dev->CreateVertexShader(c->GetBufferPointer(), c->GetBufferSize(), NULL, &v->dvs); c->Release(); } }
    if (!p->dtry && p->paint) { p->dtry = true; g_dmgps = true; g_pskey = (uint32_t)(p->key ^ p->key >> 32); uint32_t tm; if (ID3D11PixelShader* q = build_ps(fp, nfp, &tm, (void* volatile*)&p->dps)) p->dps = q; g_dmgps = false; }
}
static bool dmg_draw(bool car) {   // called for every draw: true = its car is damaged, and how is in b3
    static int last = -1; static uint32_t lseq; static float ln; int hit = -1; static float near_ = -0.2f;
    if (car && dmg_any()) {
        static uint32_t frame = ~0u; static bool some; if (frame != g_frame) { frame = g_frame; some = false; for (auto& c : g_fx->cars) if (c.scratch > 0) some = true; }
        if (some) {
            const float* K = (const float*)g_vconst; static uint32_t hint; auto d3 = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
            for (uint32_t n = 0; n < 508; n++) { const uint32_t i = (hint + n) % 508; const float *a = K + i * 4, *b = a + 4, *c = a + 8, *d = a + 12; float dd = d3(d, d); if (!(fabsf(dd - 1) < 1e-2f)) continue;
                const float aa = d3(a, a), bb = d3(b, b); if (!(aa > 0.2f && aa < 40000 && bb > 0.2f && bb < 40000) || fabsf(d3(a, d)) > 5e-3f * sqrtf(aa) || fabsf(d3(b, d)) > 5e-3f * sqrtf(bb)) continue;
                const float A = d3(c, d); if (fabsf(A) < 0.5f || fabsf(c[3] - A * d[3]) < 1e-4f) continue;
                near_ = c[3] - A * d[3]; hint = i; const float o[3] = {a[3] / sqrtf(aa), b[3] / sqrtf(bb), -d[3]}; float best = 1.7f * 1.7f; int bv = 0;
                for (int v = 0; v < 4; v++) for (int k = 0; k < 32; k++) { const float* p = g_fx->view[v].p[k]; float x = p[0] - o[0], y = p[1] - o[1], z = p[2] - o[2], q = x * x + y * y + z * z; if (q < best) { best = q; hit = k; bv = v; } }
                if (getenv("GT5P_DMGLOG")) { static int nl; if (nl++ < 60) logf_("[DMG] c%u origin %.2f %.2f %.2f car %d off %.2f view %d vp %08x\n", i, o[0], o[1], o[2], hit, sqrtf(best), bv, (uint32_t)g_drawvs->key); }
                break; }
            if (hit >= 0 && !(g_fx->cars[hit].scratch > 0)) hit = -1;
        }
    }
    const uint32_t seq = hit >= 0 ? g_fx->cars[hit].seq : 0; if (hit < 0) return false; if (hit == last && seq == lseq && near_ == ln && g_dmgcb) return true; ln = near_; last = hit; lseq = seq;
    if (!g_dmgcb) { D3D11_BUFFER_DESC bd = {48, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0}; if (FAILED(dev->CreateBuffer(&bd, NULL, &g_dmgcb))) return false; }
    float v[12] = {}; if (hit >= 0) { auto& c = g_fx->cars[hit]; float m = 0; for (int i = 0; i < 8; i++) { v[i] = c.dent[i]; if (v[i] > m) m = v[i]; } v[8] = c.scratch; v[9] = (float)hit; v[10] = m; v[11] = near_; }
    rctx->UpdateSubresource(g_dmgcb, 0, NULL, v, 0, 0); rctx->VSSetConstantBuffers(3, 1, &g_dmgcb); rctx->PSSetConstantBuffers(3, 1, &g_dmgcb); return true;
}
