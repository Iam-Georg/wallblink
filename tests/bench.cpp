// External measuring tool: measures the real screen contents (DXGI desktop duplication).
// Expects a running Wallblink with hotkey Win+Y (or BENCH_ALT=1 for Ctrl+Alt+W) and the dark default taskbar color.
//   bench open N [gap ms]   hotkey -> window visible, N runs
//   bench fps ms            frame rate while scrolling with the mouse wheel
//   bench do <steps...>  key:VK  ctrl:VK  text:abc  wheel:n  click:x,y  wait:ms  shot:file.png  hotkey  vis  pos:x,y
//                           down:VK  up:VK  cshift:VK  rdown:x,y  rup  ldown:x,y  lup  pv (is the preview visible?)  shotp:file.png (preview)
#include "../src/util.h"
#include <algorithm>
#include <cstdio>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wincodec.h>

static void key(WORD vk, bool up, wchar_t uni = 0) {
    INPUT i{};
    i.type = INPUT_KEYBOARD;
    i.ki.wVk = uni ? 0 : vk;
    i.ki.wScan = uni ? uni : WORD(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    i.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (uni ? KEYEVENTF_UNICODE : 0);
    if (!uni && ((vk >= VK_PRIOR && vk <= VK_DOWN) || vk == VK_DELETE)) i.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    SendInput(1, &i, sizeof i);
}
static void tap(WORD vk) { key(vk, false); key(vk, true); }
static const bool g_win = GetEnvironmentVariableW(L"BENCH_ALT", nullptr, 0) == 0;   // Win+Y or Ctrl+Alt+W
static bool gameInFront() {
    wchar_t c[64] = L"";
    GetClassNameW(GetForegroundWindow(), c, 64);
    return !wcscmp(c, L"UnrealWindow");
}
static double hotkeyDown() {
    if (gameInFront()) { printf("ABORTED: a game is in front\n"); fflush(stdout); ExitProcess(3); }
    if (g_win) key(VK_LWIN, false);
    else { key(VK_CONTROL, false); key(VK_MENU, false); }
    double t = nowMs();
    key(g_win ? 'Y' : 'W', false);
    return t;
}
static void hotkeyUp() {
    key(g_win ? 'Y' : 'W', true);
    if (g_win) key(VK_LWIN, true);
    else { key(VK_MENU, true); key(VK_CONTROL, true); }
}
static void wheel(int d) {
    INPUT i{};
    i.type = INPUT_MOUSE;
    i.mi.dwFlags = MOUSEEVENTF_WHEEL;
    i.mi.mouseData = DWORD(d);
    SendInput(1, &i, sizeof i);
}
// Only types while Wallblink (or its folder dialog) has the focus. Aborts otherwise.
static void guard() {
    DWORD pid = 0, n = MAX_PATH * 4;
    wchar_t p[MAX_PATH * 4] = L"";
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) { QueryFullProcessImageNameW(h, 0, p, &n); CloseHandle(h); }
    std::wstring s = p;
    if (s.size() < 14 || s.substr(s.size() - 14) != L"\\Wallblink.exe") { printf("ABORTED: Wallblink does not have the focus\n"); fflush(stdout); ExitProcess(2); }
}
static HWND wnd() { return FindWindowW(L"WallblinkWindow", nullptr); }

struct Dup {
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGIOutputDuplication> dup;
    ComPtr<ID3D11Texture2D> px;
    bool init() {
        D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
        ComPtr<IDXGIDevice> d;
        ComPtr<IDXGIAdapter> a;
        ComPtr<IDXGIOutput> o;
        ComPtr<IDXGIOutput1> o1;
        if (!dev || FAILED(dev.As(&d)) || FAILED(d->GetAdapter(&a)) || FAILED(a->EnumOutputs(0, &o)) || FAILED(o.As(&o1))) return false;
        HRESULT hr = o1->DuplicateOutput(dev.Get(), &dup);
        if (FAILED(hr)) { printf("DuplicateOutput 0x%08lx\n", (unsigned long)hr); return false; }
        D3D11_TEXTURE2D_DESC t{1, 1, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
        return SUCCEEDED(dev->CreateTexture2D(&t, nullptr, &px));
    }
    // Waits for the next frame; returns its composition time in ms, or 0.
    double next(UINT timeout, int x, int y, uint32_t* color) {
        DXGI_OUTDUPL_FRAME_INFO fi{};
        ComPtr<IDXGIResource> r;
        if (FAILED(dup->AcquireNextFrame(timeout, &fi, &r))) return 0;
        if (color) {
            ComPtr<ID3D11Texture2D> t;
            r.As(&t);
            D3D11_BOX b{UINT(x), UINT(y), 0, UINT(x) + 1, UINT(y) + 1, 1};
            ctx->CopySubresourceRegion(px.Get(), 0, 0, 0, 0, t.Get(), 0, &b);
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(ctx->Map(px.Get(), 0, D3D11_MAP_READ, 0, &m))) { *color = *(uint32_t*)m.pData & 0xFFFFFF; ctx->Unmap(px.Get(), 0); }
        }
        dup->ReleaseFrame();
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return fi.LastPresentTime.QuadPart ? double(fi.LastPresentTime.QuadPart) * 1000.0 / double(f.QuadPart) : -1;
    }
};

static void stats(const char* n, std::vector<double> v) {
    if (v.empty()) { printf("%s: no values\n", n); return; }
    std::sort(v.begin(), v.end());
    double s = 0;
    for (double x : v) s += x;
    printf("%s: n=%zu min %.2f  avg %.2f  p50 %.2f  p95 %.2f  p99 %.2f  max %.2f ms\n", n, v.size(), v[0], s / v.size(),
           v[v.size() / 2], v[size_t(v.size() * .95)], v[size_t(v.size() * .99)], v.back());
}

static HWND previewWnd() { return FindWindowW(L"WallblinkPreview", nullptr); }
static void shot(const wchar_t* file, HWND target, bool windowOnly = false) {
    RECT r{0, 0, 1, 1};
    GetWindowRect(target, &r);
    int m = 0, w = r.right - r.left + 2 * m, h = r.bottom - r.top + 2 * m;
    HDC s = GetDC(nullptr), d = CreateCompatibleDC(s);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP b = CreateDIBSection(d, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    SelectObject(d, b);
    if (windowOnly) PrintWindow(target, d, 2 /* PW_RENDERFULLCONTENT */);   // without other windows on top of it
    else BitBlt(d, 0, 0, w, h, s, r.left - m, r.top - m, SRCCOPY);
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICStream> st;
    ComPtr<IWICBitmapEncoder> e;
    ComPtr<IWICBitmapFrameEncode> f;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    wic->CreateStream(&st);
    st->InitializeFromFilename(file, GENERIC_WRITE);
    wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &e);
    e->Initialize(st.Get(), WICBitmapEncoderNoCache);
    e->CreateNewFrame(&f, nullptr);
    f->Initialize(nullptr);
    f->SetSize(w, h);
    WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
    f->SetPixelFormat(&pf);
    ComPtr<IWICBitmap> wb;
    ComPtr<IWICBitmapSource> cv;
    wic->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppBGR, w * 4, w * 4 * h, (BYTE*)bits, &wb);
    WICConvertBitmapSource(GUID_WICPixelFormat24bppBGR, wb.Get(), &cv);
    f->WriteSource(cv.Get(), nullptr);
    f->Commit();
    e->Commit();
    DeleteObject(b);
    DeleteDC(d);
    ReleaseDC(nullptr, s);
}

int wmain(int argc, wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (argc < 2 || !wnd()) { printf("Wallblink is not running\n"); return 1; }
    std::wstring mode = argv[1];
    if (mode == L"open") {
        Dup d;
        if (!d.init()) return 1;
        int n = argc > 2 ? _wtoi(argv[2]) : 20, fail = 0;
        int gap = argc > 3 ? _wtoi(argv[3]) : 300;
        std::vector<double> comp, seen;
        for (int i = 0; i < n; ++i) {
            Sleep(gap);
            while (d.next(0, 0, 0, nullptr)) {}
            RECT r;
            GetWindowRect(wnd(), &r);
            int x = (r.left + r.right) / 2, y = r.top + 5;
            double t0 = hotkeyDown(), c = 0, s = 0;
            while (nowMs() - t0 < 1000) {
                uint32_t col = 0;
                double t = d.next(50, x, y, &col);
                if (t && col == 0x1C1C1C) { c = t; s = nowMs(); break; }
            }
            hotkeyUp();
            if (c > 0) { comp.push_back(c - t0); seen.push_back(s - t0); } else ++fail;
            Sleep(120);
            (guard(), tap(VK_ESCAPE));
        }
        stats("hotkey -> composed (DWM)", comp);
        stats("hotkey -> read back from the screen", seen);
        printf("failures: %d\n", fail);
    } else if (mode == L"fps") {
        Dup d;
        if (!d.init()) return 1;
        hotkeyDown();
        hotkeyUp();
        Sleep(400);
        RECT wr;
        GetWindowRect(wnd(), &wr);
        SetCursorPos((wr.left + wr.right) / 2, (wr.top + wr.bottom) / 2);   // the wheel goes to the window under the cursor
        while (d.next(0, 0, 0, nullptr)) {}   // do not count the old still frame
        double t0 = nowMs(), last = 0, nextWheel = 0, dur = argc > 2 ? _wtof(argv[2]) : 3000;
        int dir = -1, k = 0;
        std::vector<double> iv;
        while (nowMs() - t0 < dur) {
            if (nowMs() > nextWheel) { wheel(120 * dir); nextWheel = nowMs() + 60; if (++k % 25 == 0) dir = -dir; }
            double t = d.next(20, 0, 0, nullptr);
            if (t > 0) { if (last) iv.push_back(t - last); last = t; }
        }
        stats("frame interval while scrolling", iv);
        double s = 0;
        for (double x : iv) s += x;
        printf("frames/s: %.1f\n", iv.size() * 1000 / s);
        (guard(), tap(VK_ESCAPE));
    } else if (mode == L"do") {
        for (int i = 2; i < argc; ++i) {
            std::wstring a = argv[i], v;
            if (auto p = a.find(L':'); p != a.npos) { v = a.substr(p + 1); a = a.substr(0, p); }
            if (a == L"key" || a == L"click" || a == L"wheel" || a == L"ctrl" || a == L"text" || a == L"down" || a == L"cshift" || a == L"rdown") guard();
            if (a == L"key") tap(WORD(wcstol(v.c_str(), nullptr, 0)));
            else if (a == L"ctrl") { key(VK_CONTROL, false); tap(WORD(wcstol(v.c_str(), nullptr, 0))); key(VK_CONTROL, true); }
            else if (a == L"text") for (wchar_t c : v) { guard(); key(0, false, c); key(0, true, c); Sleep(8); }
            else if (a == L"wheel") wheel(_wtoi(v.c_str()) * 120);
            else if (a == L"wait") Sleep(_wtoi(v.c_str()));
            else if (a == L"shot") shot(v.c_str(), wnd());
            else if (a == L"shotw") shot(v.c_str(), wnd(), true);
            else if (a == L"shotp") shot(v.c_str(), previewWnd());
            else if (a == L"pv") printf("preview=%d foreground=%d\n", previewWnd() && IsWindowVisible(previewWnd()), GetForegroundWindow() == wnd());
            else if (a == L"down") key(WORD(wcstol(v.c_str(), nullptr, 0)), false);
            else if (a == L"up") key(WORD(wcstol(v.c_str(), nullptr, 0)), true);
            else if (a == L"cshift") { key(VK_CONTROL, false); key(VK_SHIFT, false); tap(WORD(wcstol(v.c_str(), nullptr, 0))); key(VK_SHIFT, true); key(VK_CONTROL, true); }
            else if (a == L"rup") { INPUT in{}; in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_RIGHTUP; SendInput(1, &in, sizeof in); }
            else if (a == L"hotkey") { hotkeyDown(); hotkeyUp(); }
            else if (a == L"vis") printf("visible=%d foreground=%d\n", IsWindowVisible(wnd()), GetForegroundWindow() == wnd());
            else if (a == L"lup") { INPUT in{}; in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_LEFTUP; SendInput(1, &in, sizeof in); }
            else if (a == L"pos" || a == L"click" || a == L"rdown" || a == L"ldown") {   // relative to the window
                RECT r;
                GetWindowRect(wnd(), &r);
                int x = _wtoi(v.c_str()); if (x < 0) x += r.right - r.left; int y = _wtoi(v.substr(v.find(L',') + 1).c_str());
                SetCursorPos(r.left + x, r.top + y);
                Sleep(30);
                if (a == L"ldown") { guard(); INPUT in{}; in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_LEFTDOWN; SendInput(1, &in, sizeof in); }
                if (a == L"rdown") { INPUT in{}; in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_RIGHTDOWN; SendInput(1, &in, sizeof in); }
                if (a == L"click") {
                    INPUT in[2]{};
                    in[0].type = in[1].type = INPUT_MOUSE;
                    in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
                    in[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
                    SendInput(2, in, sizeof(INPUT));
                }
            }
        }
    }
    return 0;
}
