// Smoke of the races as volumes (--smoke, NOTES bf): the game's program for its smoke pictures gets smoke.hlsl in place of the picture. Included by gpu.cpp before build_ps.
// GT5P_SMOKE=file.hlsl reads the text from a file; `knob 5 N` (another N each time) reads it again in a running game.
enum { SMOKE_KEY = 0xF93F6E4E };
static const char* SMOKE_SRC =
#include "smoke.hlsl"
;
static const char* smoke_src() {
    static char own[32768]; const char* f = getenv("GT5P_SMOKE"); if (!f) return SMOKE_SRC; FILE* h = fopen(f, "rb"); if (!h) return SMOKE_SRC; memset(own, 0, sizeof own); fread(own, 1, sizeof own - 1, h); fclose(h);
    char* e = strstr(own, ")HLSL"); if (e) *e = 0; char* b = strchr(own, '\n'); return own[0] == 'R' && b ? b : own; }
static ID3D11ShaderResourceView* smoke_noise() {   // 32^3 cells of billows that repeat, plus a border
    static ID3D11ShaderResourceView* v; static bool tried; if (tried) return v; tried = true; const int N = 32, B = N + 2; std::vector<float> a(N * N * N); std::vector<uint8_t> o(B * B * B);
    auto hash = [](int x, int y, int z, int s) { uint32_t h = (uint32_t)(x * 73856093) ^ (uint32_t)(y * 19349663) ^ (uint32_t)(z * 83492791) ^ (uint32_t)(s * 2654435761u); h ^= h >> 13; h *= 0x5bd1e995; h ^= h >> 15; return (h & 0xFFFF) / 65535.f; };
    float lo = 9, hi = -9; for (int z = 0; z < N; z++) for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) { float r = 0, amp = 1;
        for (int k = 0, f = 4; k < 3; k++, f *= 2, amp *= 0.5f) { float p[3] = {x * f / (float)N, y * f / (float)N, z * f / (float)N}, best = 9; int c[3] = {(int)p[0], (int)p[1], (int)p[2]};   // distance to the nearest of scattered points = round billows
            for (int i = -1; i < 2; i++) for (int j = -1; j < 2; j++) for (int l = -1; l < 2; l++) { int q[3] = {(c[0] + i + f) % f, (c[1] + j + f) % f, (c[2] + l + f) % f}; float d[3] = {c[0] + i + hash(q[0], q[1], q[2], k * 3) - p[0], c[1] + j + hash(q[0], q[1], q[2], k * 3 + 1) - p[1], c[2] + l + hash(q[0], q[1], q[2], k * 3 + 2) - p[2]}; float e = d[0] * d[0] + d[1] * d[1] + d[2] * d[2]; if (e < best) best = e; }
            r += amp * (1 - sqrtf(best)); }
        a[(z * N + y) * N + x] = r; if (r < lo) lo = r; if (r > hi) hi = r; }
    for (int z = 0; z < B; z++) for (int y = 0; y < B; y++) for (int x = 0; x < B; x++) o[(z * B + y) * B + x] = (uint8_t)((a[(((z + N - 1) % N) * N + (y + N - 1) % N) * N + (x + N - 1) % N] - lo) / (hi - lo) * 255);
    D3D11_TEXTURE3D_DESC d = {(UINT)B, (UINT)B, (UINT)B, 1, DXGI_FORMAT_R8_UNORM, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0}; D3D11_SUBRESOURCE_DATA s = {o.data(), (UINT)B, (UINT)(B * B)}; ID3D11Texture3D* t = NULL;
    if (SUCCEEDED(dev->CreateTexture3D(&d, &s, &t))) { dev->CreateShaderResourceView(t, NULL, &v); t->Release(); } return v;
}
