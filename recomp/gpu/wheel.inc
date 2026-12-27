// Steering wheels: read through DirectInput and turned by a force made of what the front tyres do (GtDbg::ffb, runtime/drive.inc). Own thread, 250 times a second; nothing happens without a wheel.
// Pedals: accelerator Y, brake Rz (Logitech, Thrustmaster, Fanatec in their usual setting); --wheelpedals=1: Y and Rz the other way round. --ffb=N strength in % (100), 0 = off, --ffbflip = other direction.
#include <dinput.h>
static struct { IDirectInput8A* di; IDirectInputDevice8A* d; IDirectInputEffect* e; bool ff, acq; char name[MAX_PATH]; } W;
static BOOL CALLBACK wh_found(const DIDEVICEINSTANCEA* i, void*) {
    if (GET_DIDEVICE_TYPE(i->dwDevType) != DI8DEVTYPE_DRIVING) return DIENUM_CONTINUE;
    if (FAILED(W.di->CreateDevice(i->guidInstance, &W.d, NULL))) { W.d = NULL; return DIENUM_CONTINUE; } strncpy(W.name, i->tszProductName, sizeof W.name - 1); return DIENUM_STOP; }
static bool wh_open() {
    W.d = NULL; W.e = NULL; W.acq = false; if (FAILED(W.di->EnumDevices(DI8DEVCLASS_GAMECTRL, wh_found, NULL, DIEDFL_ATTACHEDONLY)) || !W.d) return false;
    DIDEVCAPS cp; memset(&cp, 0, sizeof cp); cp.dwSize = sizeof cp; W.ff = SUCCEEDED(W.d->GetCapabilities(&cp)) && (cp.dwFlags & DIDC_FORCEFEEDBACK);
    if (FAILED(W.d->SetDataFormat(&c_dfDIJoystick2)) || FAILED(W.d->SetCooperativeLevel(P.hwnd, (W.ff ? DISCL_EXCLUSIVE : DISCL_NONEXCLUSIVE) | DISCL_BACKGROUND))) { W.d->Release(); W.d = NULL; return false; }
    static const DWORD ax[] = {DIJOFS_X, DIJOFS_Y, DIJOFS_Z, DIJOFS_RZ}; for (DWORD o : ax) { DIPROPRANGE r; memset(&r, 0, sizeof r); r.diph.dwSize = sizeof r; r.diph.dwHeaderSize = sizeof r.diph; r.diph.dwHow = DIPH_BYOFFSET; r.diph.dwObj = o; r.lMin = -32768; r.lMax = 32767; W.d->SetProperty(DIPROP_RANGE, &r.diph); }
    if (W.ff) { DIPROPDWORD p; memset(&p, 0, sizeof p); p.diph.dwSize = sizeof p; p.diph.dwHeaderSize = sizeof p.diph; p.diph.dwHow = DIPH_DEVICE; p.dwData = DIPROPAUTOCENTER_OFF; W.d->SetProperty(DIPROP_AUTOCENTER, &p.diph);
        DWORD a = DIJOFS_X; LONG dir = 0; DICONSTANTFORCE cf = {0}; DIEFFECT ef; memset(&ef, 0, sizeof ef); ef.dwSize = sizeof ef; ef.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS; ef.dwDuration = INFINITE; ef.dwGain = DI_FFNOMINALMAX; ef.dwTriggerButton = DIEB_NOTRIGGER; ef.cAxes = 1; ef.rgdwAxes = &a; ef.rglDirection = &dir; ef.cbTypeSpecificParams = sizeof cf; ef.lpvTypeSpecificParams = &cf;
        if (FAILED(W.d->CreateEffect(GUID_ConstantForce, &ef, &W.e, NULL))) W.e = NULL; }
    logf_("[WHEEL] %s, force feedback %s\n", W.name, W.e ? "on" : "not available"); return true;
}
static DWORD WINAPI wh_thread(void*) {
    while (!P.hwnd) Sleep(500);
    if (FAILED(DirectInput8Create(GetModuleHandleA(NULL), DIRECTINPUT_VERSION, IID_IDirectInput8A, (void**)&W.di, NULL))) { logf_("[WHEEL] no DirectInput\n"); return 0; }
    const char* p = strstr(opts(), "--ffb="); const float gain = strstr(opts(), "--noffb") ? 0 : p ? (float)atof(p + 6) / 100 : 1; const bool flip = strstr(opts(), "--ffbflip") != NULL, swap = strstr(opts(), "--wheelpedals=1") != NULL; int fails = 0; float px = 0, vel = 0, f = 0; bool first = true;
    for (;;) {
        if (!W.d) { g_fx->wheel_on = 0; const bool ok = wh_open(); if (first && !ok) logf_("[WHEEL] none connected\n"); first = false; if (!ok) { Sleep(10000); continue; } fails = 0; }
        DIJOYSTATE2 s; const bool front = GetForegroundWindow() == P.hwnd; if (!W.acq) { W.acq = SUCCEEDED(W.d->Acquire()); if (W.acq && W.e) W.e->Start(1, 0); }
        if (W.acq) W.d->Poll(); if (!W.acq || FAILED(W.d->GetDeviceState(sizeof s, &s))) { W.acq = false; g_fx->wheel_on = 0; if (++fails > 20) { if (W.e) W.e->Release(); W.d->Release(); W.d = NULL; } Sleep(100); continue; } fails = 0;
        static bool ly, lz; if (s.lY) ly = true; if (s.lRz) lz = true;   // a pedal that has not moved yet reads 0 = half pressed
        auto ped = [](LONG v, bool seen) { if (!seen) return 0; int x = (int)((32767 - v) >> 8); return x < 6 ? 0 : x > 255 ? 255 : x; }; const int a = ped(s.lY, ly), b = ped(s.lRz, lz);
        static const uint16_t BT[14] = {0x1000, 0x2000, 0x4000, 0x8000, 0x0200, 0x0100, 0x0010, 0x0020, 0x0040, 0x0080, 0, 0, 0, 0}; uint16_t bt = 0; if (front) for (int i = 0; i < 14; i++) if (s.rgbButtons[i] & 0x80) bt |= BT[i];
        const DWORD h = s.rgdwPOV[0]; if (front && LOWORD(h) != 0xFFFF) { if (h > 29200 || h < 6800) bt |= 1; if (h > 11200 && h < 24800) bt |= 2; if (h > 20200 && h < 33800) bt |= 4; if (h > 2200 && h < 15800) bt |= 8; }
        g_fx->wheel_x = front ? s.lX : 0; g_fx->wheel_gas = front ? (swap ? b : a) : 0; g_fx->wheel_brake = front ? (swap ? a : b) : 0; g_fx->wheel_btn = bt; g_fx->wheel_on = 1;
        if (W.e) { const float x = s.lX / 32768.f; vel += ((x - px) * 250 - vel) * 0.2f; px = x; const bool live = front && !g_fx->frozen && (uint32_t)GetTickCount64() - g_fx->ffb_t < 200;
            float t = live ? g_fx->ffb * (flip ? -1 : 1) - vel * 0.06f : 0; t = t > 1 ? 1 : t < -1 ? -1 : t; f += (t - f) * 0.35f; DICONSTANTFORCE cf = {(LONG)(f * gain * 10000)}; if (cf.lMagnitude > 10000) cf.lMagnitude = 10000; if (cf.lMagnitude < -10000) cf.lMagnitude = -10000;
            DIEFFECT ef; memset(&ef, 0, sizeof ef); ef.dwSize = sizeof ef; ef.cbTypeSpecificParams = sizeof cf; ef.lpvTypeSpecificParams = &cf; if (W.e->SetParameters(&ef, DIEP_TYPESPECIFICPARAMS | DIEP_START) == DIERR_NOTEXCLUSIVEACQUIRED) W.acq = false; }
        Sleep(4);
    }
}
static void wheel_start() { if (strstr(opts(), "--nowheel")) return; HANDLE t = CreateThread(NULL, 0, wh_thread, NULL, 0, NULL); if (t) CloseHandle(t); }
// one line for the player at the top of the picture: penalties and damage (GtDbg::msg)
static void msg_draw(ID3D11DeviceContext* c, ID3D11RenderTargetView* rt0, float vx, float vy, float vw, float vh) {
    if (!g_fx || !g_fx->msg || (int32_t)(g_fx->msg_until - (uint32_t)GetTickCount64()) <= 0 || !d_menu_init()) return;
    static const char* const T[] = {"", "Penalty: corner cut", "Penalty: contact", "Puncture", "Engine damaged", "Steering damaged"}; const uint32_t id = g_fx->msg; if (id > 5) return;
    static struct { HDC dc; HBITMAP bm; uint32_t* px; ID3D11Texture2D* t; ID3D11ShaderResourceView* s; uint32_t id; bool bad; } M; const int MW = 520, MH = 64; if (M.bad) return;
    if (!M.s) { BITMAPINFO bi; memset(&bi, 0, sizeof bi); bi.bmiHeader.biSize = 40; bi.bmiHeader.biWidth = MW; bi.bmiHeader.biHeight = -MH; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; M.dc = CreateCompatibleDC(NULL); M.bm = CreateDIBSection(M.dc, &bi, DIB_RGB_COLORS, (void**)&M.px, NULL, 0); if (!M.bm) { M.bad = true; return; } SelectObject(M.dc, M.bm);
        SelectObject(M.dc, CreateFontA(-34, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Segoe UI")); SetBkMode(M.dc, TRANSPARENT); SetTextAlign(M.dc, TA_CENTER);
        D3D11_TEXTURE2D_DESC d; memset(&d, 0, sizeof d); d.Width = MW; d.Height = MH; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE; if (FAILED(dev->CreateTexture2D(&d, NULL, &M.t))) { M.bad = true; return; } dev->CreateShaderResourceView(M.t, NULL, &M.s); if (!M.s) { M.bad = true; return; } }
    if (M.id != id) { M.id = id; RECT r = {0, 0, MW, MH}; FillRect(M.dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH)); SetTextColor(M.dc, id <= 2 ? RGB(255, 200, 60) : RGB(255, 120, 90)); TextOutA(M.dc, MW / 2, 8, T[id], (int)strlen(T[id])); GdiFlush(); c->UpdateSubresource(M.t, 0, NULL, M.px, MW * 4, 0); }
    const float k = vh / 1080.f; D3D11_VIEWPORT vp = {vx + (vw - MW * k) / 2, vy + 310 * k, MW * k, MH * k, 0, 1}; c->RSSetViewports(1, &vp); c->OMSetBlendState(D.bs, NULL, 0xFFFFFFFF); c->PSSetShader(D.ps, NULL, 0); c->PSSetShaderResources(0, 1, &M.s); c->OMSetRenderTargets(1, &rt0, NULL); c->Draw(3, 0); c->OMSetBlendState(NULL, NULL, 0xFFFFFFFF);
}
