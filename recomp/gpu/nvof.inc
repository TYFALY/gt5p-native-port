// Motion between two pictures from the optical flow engine of NVIDIA cards (Turing and later). The driver ships it as nvofapi64.dll, so nothing has to be
// installed. It is separate hardware: about 1 ms per 1920x1080 pair, and it hardly slows the 3D work. Used by the motion blur in present.inc;
// other cards keep the block matching there. Only the parts needed here are declared (interface version 2.0). Included by present.inc.
typedef struct NvofH_* NvofH; typedef struct NvofB_* NvofB;
struct NvofInit { uint32_t w, h, grid, hintgrid, mode, perf, hints, cost; void* priv; uint32_t disparity, roi; };
struct NvofIn { NvofB in, ref, hints; uint32_t noTemporal, pad; void* priv; uint32_t pad2, nroi; void* roi; };
struct NvofOut { NvofB flow, cost; void* priv; };
struct NvofApi {
    int (WINAPI* create)(ID3D11Device*, ID3D11DeviceContext*, NvofH*); int (WINAPI* init)(NvofH, const NvofInit*); int (WINAPI* fmtCount)(NvofH, int, int, uint32_t*); int (WINAPI* fmt)(NvofH, int, int, DXGI_FORMAT*);
    int (WINAPI* reg)(NvofH, ID3D11Resource*, NvofB*); int (WINAPI* unreg)(NvofB); int (WINAPI* exec)(NvofH, const NvofIn*, NvofOut*); int (WINAPI* destroy)(NvofH); int (WINAPI* err)(NvofH, char*, uint32_t*);
    int (WINAPI* caps)(NvofH, int, uint32_t*, uint32_t*); void* spare[16];
};
enum { OF_W = 1920, OF_H = 1080, OF_G = 4 };
static struct { bool tried, ok; NvofApi f; NvofH h[2]; ID3D11Texture2D *in[2], *mv[2]; ID3D11RenderTargetView* inRtv[2]; ID3D11ShaderResourceView* mvSrv[2]; NvofB bin[2][2], bmv[2]; } OF;   // h[0]: new -> old picture, h[1]: old -> new
static bool of_init() {
    if (OF.tried) return OF.ok; OF.tried = true;
    if (strstr(opts(), "--nvof=0") || strstr(opts(), "--nonvof")) return false;
    HMODULE m = LoadLibraryA("nvofapi64.dll"); auto mk = m ? (int (WINAPI*)(uint32_t, NvofApi*))GetProcAddress(m, "NvOFAPICreateInstanceD3D11") : NULL;
    if (!mk || mk(0x20, &OF.f)) { logf_("[SHOW] no optical flow engine: block matching\n"); return false; }
    for (int i = 0; i < 2; i++) {
        D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d); d.Width = OF_W; d.Height = OF_H; d.MipLevels = 1; d.ArraySize = 1; d.SampleDesc.Count = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (FAILED(dev->CreateTexture2D(&d, NULL, &OF.in[i]))) return false; dev->CreateRenderTargetView(OF.in[i], NULL, &OF.inRtv[i]);
        d.Width = OF_W / OF_G; d.Height = OF_H / OF_G; d.Format = DXGI_FORMAT_R16G16_SINT;
        if (FAILED(dev->CreateTexture2D(&d, NULL, &OF.mv[i]))) return false; dev->CreateShaderResourceView(OF.mv[i], NULL, &OF.mvSrv[i]);
    }
    for (int k = 0; k < 2; k++) {
        NvofInit in = {OF_W, OF_H, OF_G, 0, 1, 20, 0, 0, NULL, 0, 0}; int e = OF.f.create(dev, ctx, &OF.h[k]); if (!e) e = OF.f.init(OF.h[k], &in);
        for (int i = 0; i < 2 && !e; i++) e = OF.f.reg(OF.h[k], OF.in[i], &OF.bin[k][i]);
        if (!e) e = OF.f.reg(OF.h[k], OF.mv[k], &OF.bmv[k]);
        if (e) { logf_("[SHOW] optical flow engine: error %d, block matching instead\n", e); return false; }
    }
    logf_("[SHOW] motion from the card's optical flow engine\n"); return OF.ok = true;
}
// cur, prev: index of the new and the old picture in OF.in. Runs on the immediate context, after the pictures have been drawn there.
static bool of_run(int cur, int prev) {
    for (int k = 0; k < 2; k++) { NvofIn in = {OF.bin[k][k ? prev : cur], OF.bin[k][k ? cur : prev], NULL, 1, 0, NULL, 0, 0, NULL}; NvofOut out = {OF.bmv[k], NULL, NULL}; if (OF.f.exec(OF.h[k], &in, &out)) { OF.ok = false; return false; } }
    return true;
}
