// Texture upscaling (--texup, ini texup=1): material textures (swizzled / DXT, 64..1024 texels) are doubled on the GPU once, when they are
// decoded, with an edge-directed 16-tap Lanczos kernel, so magnified road, wall and decal textures keep clean edges instead of the bilinear blur.
// It adds no detail that is not in the game's data. Textures the game keeps rewriting stay at their own size. Included by gpu.cpp.
static struct { int on; bool tried; ID3D11VertexShader* vs; ID3D11PixelShader* ps; uint64_t bytes; uint32_t n; } TU = {-1};
static uint64_t g_tu_budget = 1800ull << 20;   // video memory the enlarged copies may take (vram.inc lowers it when the card is full)
static bool g_noup;                                // cube faces are copied texel for texel: keep their size
static const char* TU_SRC =
"Texture2D<float4> T : register(t0);\n"
"float4 vs(uint id : SV_VertexID) : SV_Position { float2 t = float2((id << 1) & 2, id & 2); return float4(t * float2(2, -2) + float2(-1, 1), 0, 1); }\n"
"float lum(float4 c) { return dot(c, float4(0.3, 0.55, 0.15, 0.25)); }\n"
"float4 ps(float4 sp : SV_Position) : SV_Target { int w, h; T.GetDimensions(w, h); int2 sz = int2(w, h);\n"
"  float2 p = sp.xy * 0.5 - 0.5; int2 ip = (int2)floor(p); float2 f = p - ip;\n"
"  float4 c[16]; float l[16]; [unroll] for (int i = 0; i < 16; i++) { c[i] = T.Load(int3((ip + int2(i & 3, i >> 2) - 1 + sz) % sz, 0)); l[i] = lum(c[i]); }\n"   // wraps: most of these tile
"  float2 g = 0; float e = 0; [unroll] for (int k = 0; k < 4; k++) { int x = 1 + (k & 1), y = 1 + (k >> 1), q = y * 4 + x; float b = ((k & 1) ? f.x : 1 - f.x) * ((k >> 1) ? f.y : 1 - f.y);\n"
"    float2 d = float2(l[q + 1] - l[q - 1], l[q + 4] - l[q - 4]); float r = max(max(abs(l[q + 1] - l[q]), abs(l[q] - l[q - 1])), max(abs(l[q + 4] - l[q]), abs(l[q] - l[q - 4])));\n"
"    g += d * b; e += b * saturate(length(d) / (2 * r + 1e-4)); }\n"
"  float gl = length(g); float2 dir = gl > 1.0 / 512 ? g / gl : float2(1, 0); e = gl > 1.0 / 512 ? e * e : 0;\n"   // e: 1 on a clean edge, 0 on noise
"  float4 s = 0; float ws = 0; float4 mn = min(min(c[5], c[6]), min(c[9], c[10])), mx = max(max(c[5], c[6]), max(c[9], c[10]));\n"
"  [unroll] for (int j = 0; j < 16; j++) { float2 o = float2(j & 3, j >> 2) - 1 - f; float u = dot(o, dir), v = dot(o, float2(-dir.y, dir.x)) * lerp(1, 0.6, e);\n"
"    float d2 = min(u * u + v * v, 4.0), a = 0.4 * d2 - 1, b2 = 0.25 * d2 - 1; float k2 = (25.0 / 16 * a * a - 9.0 / 16) * b2 * b2; s += c[j] * k2; ws += k2; }\n"
"  float4 m = (mx - mn) * 0.12; return saturate(clamp(s / ws, mn - m, mx + m)); }\n";
static void texup_parse() { if (TU.on < 0) TU.on = strstr(opts(), "--texup") && !strstr(opts(), "--texup=0"); }
static bool texup_want(uint32_t w, uint32_t h) {
    texup_parse();
    if (!TU.on || g_noup || w < 64 || h < 64 || w > 1024 || h > 1024 || TU.bytes >= g_tu_budget) return false;
    if (!TU.tried) {
        TU.tried = true; ID3DBlob *b = NULL, *e = NULL;
        if (SUCCEEDED(D3DCompile(TU_SRC, strlen(TU_SRC), "texup", NULL, NULL, "vs", "vs_5_0", 0, 0, &b, &e))) { dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &TU.vs); b->Release(); }
        if (SUCCEEDED(D3DCompile(TU_SRC, strlen(TU_SRC), "texup", NULL, NULL, "ps", "ps_5_0", 0, 0, &b, &e))) { dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &TU.ps); b->Release(); }
        if (!TU.vs || !TU.ps) logf_("[TEXUP] shader failed: %s\n", e ? (char*)e->GetBufferPointer() : "?"); else logf_("[TEXUP] on\n");
    }
    return TU.vs && TU.ps;
}
// w x h RGBA8 texels -> a 2w x 2h texture with a full mip chain. Leaves the context state cleared (gpu_draw sets all of it afterwards).
static bool texup_make(const uint8_t* px, uint32_t w, uint32_t h, ID3D11Texture2D** t, ID3D11ShaderResourceView** srv) {
    D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d); d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE; d.Usage = D3D11_USAGE_IMMUTABLE;
    D3D11_SUBRESOURCE_DATA sd = {px, w * 4, 0}; ID3D11Texture2D *a = NULL, *o = NULL; ID3D11ShaderResourceView *av = NULL, *ov = NULL; ID3D11RenderTargetView* r = NULL;
    if (FAILED(dev->CreateTexture2D(&d, &sd, &a))) return false;
    d.Width = w * 2; d.Height = h * 2; d.MipLevels = 0; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    bool ok = SUCCEEDED(dev->CreateShaderResourceView(a, NULL, &av)) && SUCCEEDED(dev->CreateTexture2D(&d, NULL, &o)) && SUCCEEDED(dev->CreateShaderResourceView(o, NULL, &ov));
    D3D11_RENDER_TARGET_VIEW_DESC rd; memset(&rd, 0, sizeof rd); rd.Format = d.Format; rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    if (ok && SUCCEEDED(dev->CreateRenderTargetView(o, &rd, &r))) {
        ctx->ClearState(); ctx->OMSetRenderTargets(1, &r, NULL); D3D11_VIEWPORT vp = {0, 0, (float)(w * 2), (float)(h * 2), 0, 1}; ctx->RSSetViewports(1, &vp);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->VSSetShader(TU.vs, NULL, 0); ctx->PSSetShader(TU.ps, NULL, 0); ctx->PSSetShaderResources(0, 1, &av); ctx->Draw(3, 0);
        ctx->ClearState(); ctx->GenerateMips(ov);
    } else ok = false;
    if (r) r->Release(); if (av) av->Release(); a->Release();
    if (!ok) { if (ov) ov->Release(); if (o) o->Release(); return false; }
    *t = o; *srv = ov; TU.n++; return true;
}
