// The shade passes (ssao.inc, rtgi.inc, dxr.inc) took every thin blade of the 3D grass for a solid thing: blades, lawn and wall behind them went nearly black. They now get the depth of the
// scene WITHOUT the grass, so a blade is shaded like the ground behind it. The grass is the last solid draw of the scene; windows, shadows and the cockpit may still follow, so only pixels
// that the grass itself covered (depth before != after its draws) and that nothing nearer covered later go back to the depth from before. Included by gpu.cpp before ssao.inc.
static struct { bool tried, ok; uint64_t frame; int run; uint32_t w, h; Surf* ds; ID3D11Texture2D *a, *b, *o; ID3D11ShaderResourceView *as, *bs, *os; ID3D11RenderTargetView* ov; ID3D11VertexShader* vs; ID3D11PixelShader* ps; uint64_t made; } GZ;
static const char* GZ_SRC = R"HLSL(
Texture2D<float> A : register(t0); Texture2D<float> B : register(t1); Texture2D<float> Z : register(t2);
float4 vs(uint id : SV_VertexID) : SV_Position { return float4(float2((id << 1) & 2, id & 2) * float2(2, -2) + float2(-1, 1), 0, 1); }
float ps(float4 p : SV_Position) : SV_Target { int3 q = int3(p.xy, 0); float a = A.Load(q), b = B.Load(q), z = Z.Load(q); return a != b && z == b ? a : z; }
)HLSL";
static bool gz_init(Surf& s) {
    if (!GZ.tried) { GZ.tried = true; ID3DBlob *v = NULL, *p = NULL, *e = NULL;
        if (FAILED(D3DCompile(GZ_SRC, strlen(GZ_SRC), "grassz", NULL, NULL, "vs", "vs_5_0", 0, 0, &v, &e)) || FAILED(D3DCompile(GZ_SRC, strlen(GZ_SRC), "grassz", NULL, NULL, "ps", "ps_5_0", 0, 0, &p, &e))) { logf_("[GRASSZ] %s\n", e ? (char*)e->GetBufferPointer() : "?"); return false; }
        GZ.ok = SUCCEEDED(dev->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), NULL, &GZ.vs)) && SUCCEEDED(dev->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), NULL, &GZ.ps)); v->Release(); p->Release(); }
    if (!GZ.ok) return false;
    D3D11_TEXTURE2D_DESC d; s.t->GetDesc(&d); if (GZ.a && GZ.w == d.Width && GZ.h == d.Height) return true;
    IUnknown** all[] = {(IUnknown**)&GZ.as, (IUnknown**)&GZ.bs, (IUnknown**)&GZ.os, (IUnknown**)&GZ.ov, (IUnknown**)&GZ.a, (IUnknown**)&GZ.b, (IUnknown**)&GZ.o}; for (auto p : all) if (*p) { (*p)->Release(); *p = NULL; }
    GZ.w = d.Width; GZ.h = d.Height; D3D11_SHADER_RESOURCE_VIEW_DESC rd; s.zsrv->GetDesc(&rd);
    bool ok = SUCCEEDED(dev->CreateTexture2D(&d, NULL, &GZ.a)) && SUCCEEDED(dev->CreateTexture2D(&d, NULL, &GZ.b)) && SUCCEEDED(dev->CreateShaderResourceView(GZ.a, &rd, &GZ.as)) && SUCCEEDED(dev->CreateShaderResourceView(GZ.b, &rd, &GZ.bs));
    d.Format = DXGI_FORMAT_R32_FLOAT; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE; d.MiscFlags = 0;
    ok = ok && SUCCEEDED(dev->CreateTexture2D(&d, NULL, &GZ.o)) && SUCCEEDED(dev->CreateRenderTargetView(GZ.o, NULL, &GZ.ov)) && SUCCEEDED(dev->CreateShaderResourceView(GZ.o, NULL, &GZ.os));
    if (!ok) { GZ.ok = false; logf_("[GRASSZ] no memory\n"); } return ok;
}
// before every draw into the scene: grass = this one is grass. run: 0 none yet, 1 in the grass, 2 finished
static void gz_draw(Surf* ds, bool grass) {
    if (GZ.frame != g_frame) { if (!grass) return; GZ.frame = g_frame; GZ.run = 0; }
    if (GZ.run == 0 && grass && ds && ds->zsrv && gz_init(*ds)) { GZ.ds = ds; GZ.run = 1; ctx->CopyResource(GZ.a, ds->t); }
    else if (GZ.run == 1 && !grass) { GZ.run = 2; if (GZ.ds->used) ctx->CopyResource(GZ.b, GZ.ds->t); }
}
static ID3D11ShaderResourceView* gz_view(Surf& z) {   // depth for the shade passes
    if (GZ.frame != g_frame || GZ.ds != &z || !GZ.run || !GZ.ok) return z.zsrv;
    if (GZ.run == 1) gz_draw(&z, false);
    if (GZ.made != g_frame) { GZ.made = g_frame; ctx->ClearState(); ID3D11ShaderResourceView* in[3] = {GZ.as, GZ.bs, z.zsrv}; ctx->OMSetRenderTargets(1, &GZ.ov, NULL); D3D11_VIEWPORT v = {0, 0, (float)GZ.w, (float)GZ.h, 0, 1}; ctx->RSSetViewports(1, &v);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->VSSetShader(GZ.vs, NULL, 0); ctx->PSSetShader(GZ.ps, NULL, 0); ctx->PSSetShaderResources(0, 3, in); ctx->Draw(3, 0); ctx->ClearState(); }
    return GZ.os;
}
