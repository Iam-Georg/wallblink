#include "picker.h"
#include "theme.h"
#include <algorithm>
#include <cmath>
#include <dwmapi.h>
#include <random>
#include <shlwapi.h>
#include <windowsx.h>

uint32_t cBg = 0x1C1C1C, cTile = 0x292929, cSel = 0x404040, cText = 0xFFFFFF, cDim = 0x9E9E9E, cWarn = 0xF2A56B;
bool cDark = true;

namespace {

constexpr UINT_PTR kRetryTimer = 1, kColorTimer = 2;
constexpr uint32_t kDots[HueCount] = {0xE5484D, 0xF08A3C, 0xF2CB3D, 0x46B46A, 0x3E8EF0, 0x8E5BE8, 0xEC6FB4, 0x9A9A9A};
constexpr size_t kMaxScreenCopies = 300;
constexpr size_t kMaxHistory = 20;


uint32_t mix(uint32_t a, uint32_t b, float t) {
    auto m = [&](int s) { return uint32_t(std::lround(((a >> s) & 255) * (1 - t) + ((b >> s) & 255) * t)) << s; };
    return m(16) | m(8) | m(0);
}

DWORD regDword(const wchar_t* key, const wchar_t* name, DWORD def) {
    DWORD v = def, n = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, nullptr, &v, &n) == ERROR_SUCCESS ? v : def;
}

// Same base color as the taskbar: dark, light or accent color.
void loadTheme() {
    const wchar_t* k = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
    bool lightMode = regDword(k, L"SystemUsesLightTheme", 0) != 0;
    cBg = lightMode ? 0xEEEEEE : 0x1C1C1C;
    if (!lightMode && regDword(k, L"ColorPrevalence", 0)) {
        DWORD abgr = regDword(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", L"StartColorMenu", 0);
        if (abgr) cBg = (abgr & 255) << 16 | (abgr & 0xFF00) | ((abgr >> 16) & 255);
    }
    float lum = 0.299f * ((cBg >> 16) & 255) + 0.587f * ((cBg >> 8) & 255) + 0.114f * (cBg & 255);
    bool dark = cDark = lum < 140;
    cText = dark ? 0xFFFFFF : 0x1A1A1A;
    cTile = mix(cBg, cText, 0.06f);
    cSel = mix(cBg, cText, 0.16f);
    cDim = mix(cBg, cText, dark ? 0.57f : 0.62f);
    cWarn = dark ? 0xF2A56B : 0xB4540A;
}

std::wstring toLower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), DWORD(s.size()));
    return s;
}

// Prepared copies are named after the key of the original: <16 hex digits>_<w>x<h>.jpg. 0 = not a copy.
uint64_t copyKey(const std::wstring& path) {
    const wchar_t* name = wcsrchr(path.c_str(), L'\\');
    if (!name) return 0;
    wchar_t* end = nullptr;
    uint64_t key = wcstoull(name + 1, &end, 16);
    return end == name + 17 && *end == L'_' ? key : 0;
}

float easeOut(float t) { return 1 - (1 - t) * (1 - t) * (1 - t); }
// Goes slightly beyond 1 and comes back, like a spring.
float spring(float t) { t -= 1; return 1 + 2.7f * t * t * t + 1.7f * t * t; }

bool ctrlDown() { return GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0; }

} // namespace

// ---------------------------------------------------------------- Window

bool Picker::create(HINSTANCE inst, const std::wstring& cacheDir, const std::wstring& screenDir, bool hardware) {
    hardware_ = hardware;
    loadTheme();
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WallblinkWindow";
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP, wc.lpszClassName, L"Wallblink",
                            WS_POPUP, 0, 0, 100, 100, nullptr, nullptr, inst, this);
    if (!hwnd_) return false;

    BOOL on = TRUE;
    DwmSetWindowAttribute(hwnd_, DWMWA_TRANSITIONS_FORCEDISABLED, &on, sizeof on);   // appear instantly instead of fading in
    DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &on, sizeof on);
    int corner = 1;   // DWMWCP_DONOTROUND: the rounding is drawn by ourselves
    DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof corner);

    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dw_.GetAddressOf()))))
        return false;
    for (auto& f : readLines(dataDir + L"\\favorites.txt")) favs_.insert(toLower(f));
    history_ = readLines(dataDir + L"\\history.txt");
    for (auto& u : readLines(dataDir + L"\\usage.txt"))   // <count><tab><path>
        if (size_t p = u.find(L'\t'); p != u.npos)
            if (int n = _wtoi(u.c_str()); n > 0) uses_[u.substr(p + 1)] = n;
    if (auto done = readLines(dataDir + L"\\auto.txt"); !done.empty()) autoDone_ = done[0];
    for (auto& c : readLines(dataDir + L"\\colors.txt")) {   // <key> <hues> <accent>, all hexadecimal
        wchar_t* p = nullptr;
        uint64_t key = wcstoull(c.c_str(), &p, 16);
        PictureColor v;
        v.hues = uint8_t(wcstoul(p, &p, 16));
        v.accent = uint32_t(wcstoul(p, &p, 16)) & 0xFFFFFF;
        if (key && v.hues) colors_[key] = v;
    }
    pool_.start(hwnd_, WM_THUMBS, cacheDir, screenDir);

    // Prepare the window for the primary monitor right away.
    mi_.cbSize = sizeof mi_;
    GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi_);
    applyLayout(computeLayout(mi_, GetDpiForWindow(hwnd_)));
    render(0);
    return true;
}

void Picker::destroy() {
    endPreview();
    if (preview_) DestroyWindow(preview_);
    preview_ = nullptr;
    pool_.stop();
    dropGfx();
    if (hwnd_) DestroyWindow(hwnd_);
    hwnd_ = nullptr;
}

LRESULT CALLBACK Picker::wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE)
        SetWindowLongPtrW(h, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto* p = reinterpret_cast<Picker*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (p && p->hwnd_) return p->handle(m, w, l);
    return DefWindowProcW(h, m, w, l);
}

LRESULT Picker::handle(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_THUMBS: onThumbs(); return 0;
        case WM_HOTKEY:
            if (capturing_) { capturing_ = false; note_.clear(); rebuildSettings(); }   // the same hotkey again
            else toggle(nowMs());
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(w) == WA_INACTIVE && visible_) hide(false);   // click outside
            return 0;
        case WM_KEYDOWN:
            if (eatChar_ && (l & (1 << 30))) return 0;   // captured key is still held
            eatChar_ = false;
            if (w == VK_RETURN && (l & (1 << 30))) return 0;   // holding Enter must not pick on the next page
            if (capturing_) { captureHotkey(w); return 0; }
            if (settings_ && !(w == VK_OEM_COMMA && ctrlDown())) { settingsKey(w); return 0; }
            if (w != VK_SPACE) onKey(w);
            else if (!(l & (1 << 30)) && (filter_.empty() || !typing_)) startPreview(sel_);   // not for key repeats
            return 0;
        case WM_KEYUP: if (w == VK_SPACE && !previewMouse_) endPreview(); return 0;
        case WM_CHAR: if (!eatChar_) onChar(wchar_t(w)); return 0;
        // Alt alone or Alt+key must neither beep nor open a menu.
        case WM_SYSKEYDOWN:
            if (w == VK_F4) hide(true);
            else if (capturing_) captureHotkey(w);
            return 0;
        case WM_SYSKEYUP:
        case WM_SYSCHAR: return 0;
        case WM_MOUSEMOVE: {
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            // The first message after showing arrives without real movement.
            if (lastMouse_.x != -1 && (p.x != lastMouse_.x || p.y != lastMouse_.y)) {
                lamp_ = {float(p.x), float(p.y)};
                lampOn_ = true;
                if (sizing_) slideTo(p.x);
                else updateHover(p);
                invalidate();
            }
            lastMouse_ = p;
            if (!tracking_) {
                TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, hwnd_, 0};
                tracking_ = TrackMouseEvent(&t) != 0;
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            tracking_ = false;
            lastMouse_ = {-2, -2};
            lampOn_ = false;
            updateHover(lastMouse_);
            invalidate();
            return 0;
        case WM_LBUTTONDOWN: {
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (overButton(p) != SizeBtn) return 0;
            SetCapture(hwnd_);
            sizing_ = true;
            slideTo(p.x);
            return 0;
        }
        case WM_LBUTTONUP: {
            if (sizing_) { ReleaseCapture(); return 0; }
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (int b = overButton(p)) { click(b); return 0; }
            int h = hitTest(p);
            if (h < 0) return 0;
            Part part = overPart(p, h);
            if (part == StarPart) { toggleFavorite(h); return 0; }
            select(h);
            if (part == EyePart) startPreview(h);   // stays until the next click or Esc
            else pick(h);
            return 0;
        }
        case WM_RBUTTONDOWN: {
            int h = hitTest({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            if (h < 0) return 0;
            select(h);
            SetCapture(hwnd_);
            previewMouse_ = true;
            startPreview(h);
            return 0;
        }
        case WM_RBUTTONUP: if (previewMouse_) ReleaseCapture(); return 0;
        case WM_CAPTURECHANGED:
            sizing_ = false;
            if (previewMouse_) endPreview();
            return 0;
        case WM_MOUSEWHEEL: {
            if (settings_) return 0;
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(hwnd_, &p);
            bool size = GET_KEYSTATE_WPARAM(w) & MK_CONTROL, tabs = p.y >= lay_.searchH && p.y < lay_.headH && !tabs_.empty();
            if (size || tabs) {
                wheel_ += GET_WHEEL_DELTA_WPARAM(w);
                int n = wheel_ / WHEEL_DELTA;
                wheel_ %= WHEEL_DELTA;
                if (n && size) changeColumns(columns_ - n);   // up = larger
                else if (n) nextTab(n > 0 ? -1 : 1);
                return 0;
            }
            scrollTo(scrollTarget_ - GET_WHEEL_DELTA_WPARAM(w) / float(WHEEL_DELTA) * lay_.rowH, false);
            // Keep the selection inside the visible area (same column).
            if (!view_.empty()) {
                int first = int(std::ceil(scrollTarget_ / lay_.rowH - 0.01f));
                int last = std::max(first, int((scrollTarget_ + lay_.viewH) / lay_.rowH + 0.01f) - 1);
                int row = std::clamp(sel_ / lay_.cols, first, last);
                sel_ = std::clamp(row * lay_.cols + sel_ % lay_.cols, 0, int(view_.size()) - 1);
            }
            hover_ = -1;
            part_ = NoPart;
            requestThumbs();
            invalidate();
            return 0;
        }
        case WM_TIMER:
            if (w == kRetryTimer) { KillTimer(hwnd_, kRetryTimer); requestThumbs(); }
            if (w == kAutoTimer) autoCheck();
            if (w == kColorTimer) { KillTimer(hwnd_, kColorTimer); saveColors(); }
            return 0;
        case WM_SETTINGCHANGE:
            if (l && !wcscmp(reinterpret_cast<const wchar_t*>(l), L"ImmersiveColorSet")) { loadTheme(); light_.Reset(); invalidate(); }
            return 0;
        case WM_TIMECHANGE: autoCheck(); return 0;
        case WM_POWERBROADCAST: if (w == PBT_APMRESUMEAUTOMATIC) autoCheck(); return TRUE;
        case WM_DISPLAYCHANGE: endPreview(); prefetchAll(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: ValidateRect(hwnd_, nullptr); invalidate(); return 0;
        case WM_DPICHANGED: return 0;   // the size is computed when showing the window
        case WM_CLOSE: PostQuitMessage(0); return 0;
    }
    if (m >= WM_APP + 10 && m < WM_APP + 100 && onMessage) { onMessage(m, w); return 0; }
    return DefWindowProcW(hwnd_, m, w, l);
}

int Picker::run() {
    MSG msg;
    for (;;) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return int(msg.wParam);
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (visible_ && dirty_) {
            HANDLE h = gfx_.frameWaitable();
            DWORD n = h ? 1 : 0;
            DWORD r = MsgWaitForMultipleObjectsEx(n, &h, 100, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if ((n && r == WAIT_OBJECT_0) || r == WAIT_TIMEOUT) render(1);
        } else {
            MsgWaitForMultipleObjectsEx(0, nullptr, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
    }
}

void Picker::invalidate() {
    if (!dirty_) lastFrame_ = 0;   // animation restarts
    dirty_ = true;
}

// ---------------------------------------------------------------- Show / hide

void Picker::show(double t0) {
    if (visible_) return;
    prevFg_ = GetForegroundWindow();
    wchar_t cls[64] = L"";
    if (prevFg_) GetClassNameW(prevFg_, cls, 64);
    bool desktop = !prevFg_ || !wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd");
    POINT cur{};
    GetCursorPos(&cur);
    HMONITOR mon = desktop ? MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST)
                           : MonitorFromWindow(prevFg_, MONITOR_DEFAULTTONEAREST);
    GetMonitorInfoW(mon, &mi_);
    typing_ = false;

    // Move to the target monitor first, then Windows reports its DPI.
    SetWindowPos(hwnd_, nullptr, mi_.rcWork.left, mi_.rcWork.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    Layout l = computeLayout(mi_, GetDpiForWindow(hwnd_));
    if (l.w != lay_.w || l.h != lay_.h || l.dpi != lay_.dpi) applyLayout(l);
    place();
    hover_ = -1;
    hot_ = NoBtn;
    part_ = NoPart;
    tracking_ = false;
    lastMouse_ = {-1, -1};
    uint64_t before = current_;
    readCurrent();   // may have been changed outside the app
    if (current_ != before) selectCurrent();
    animate_ = !motion || motion();
    openMs_ = 0;
    lampOn_ = false;
    lampA_ = 0;
    double t1 = nowMs();
    render(0);   // finished frame before the window appears
    double t2 = nowMs();
    visible_ = true;
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd_);
    double t3 = nowMs();
    dirty_ = true;
    lastFrame_ = 0;
    frameTimes_.clear();
    renderTimes_.clear();
    if (g_logOn) {
        DwmFlush();
        size_t ready = 0;
        for (auto& i : view_) ready += i->bmp != nullptr;
        logf("show: layout %.2f render %.2f showwindow %.2f composited %.2f total %.2f ms, thumbs ready %zu, fg=%d", t1 - t0,
             t2 - t1, t3 - t2, nowMs() - t3, nowMs() - t0, ready, GetForegroundWindow() == hwnd_);
    }
}

void Picker::hide(bool restoreFocus) {
    if (!visible_) return;
    endPreview();
    if (sizing_) ReleaseCapture();
    if (preview_) DestroyWindow(preview_);
    preview_ = nullptr;
    visible_ = false;
    dirty_ = false;
    capturing_ = eatChar_ = false;
    chooseFor_ = 0;
    ShowWindow(hwnd_, SW_HIDE);
    if (restoreFocus && prevFg_ && IsWindowVisible(prevFg_) && GetForegroundWindow() != prevFg_) SetForegroundWindow(prevFg_);

    if (g_logOn && !frameTimes_.empty()) {
        auto stat = [](std::vector<float> v, const char* n) {
            std::sort(v.begin(), v.end());
            float sum = 0;
            for (float x : v) sum += x;
            logf("%s: n=%zu avg %.2f p50 %.2f p99 %.2f max %.2f ms", n, v.size(), sum / v.size(), v[v.size() / 2],
                 v[size_t(v.size() * 0.99)], v.back());
        };
        stat(frameTimes_, "frame interval");
        stat(renderTimes_, "render");
    }

    // Prepare the next opening and free everything it does not need.
    status_.clear();
    openSettings(false);
    if (resort_) sortItems();
    if (resort_ || !filter_.empty() || !tab_.empty() || hue_ >= 0) {   // the next opening shows everything again
        filter_.clear();
        tab_.clear();
        hue_ = -1;
        applyFilter(false);
    }
    resort_ = false;
    selectCurrent();   // only confirmed choices count, a mere highlight is dropped
    releaseThumbs(false);
    if (gfx_) gfx_.trim();
    HeapCompact(GetProcessHeap(), 0);
    autoCheck();   // may have become due while the window was open
}

// ---------------------------------------------------------------- Layout

void Picker::place(int top) {
    const RECT& w = mi_.rcWork;
    int y = top == INT_MIN ? w.top + (w.bottom - w.top - lay_.h) / 2 : std::max(int(w.top), std::min(top, int(w.bottom) - lay_.h));
    SetWindowPos(hwnd_, HWND_TOPMOST, w.left + (w.right - w.left - lay_.w) / 2, y, lay_.w, lay_.h, SWP_NOACTIVATE);
}

void Picker::setNames(bool show) {
    if (show == names_) return;
    names_ = show;
    labelA_ = 0;
    relayout();
}

void Picker::setColumns(int n) {
    if (n == columns_) return;
    columns_ = n;
    relayout();
}

void Picker::relayout() {
    if (!lay_.w) return;   // no window yet
    int top = int(std::lround(scrollTarget_ / lay_.rowH)) * lay_.cols;
    Layout l = computeLayout(mi_, UINT(lay_.dpi));
    scrollTarget_ = float(top / l.cols * l.rowH);   // the same pictures stay at the top
    applyLayout(l);
    if (visible_) {   // the top bar stays where it is, so the button does not move away from the mouse
        RECT r{};
        GetWindowRect(hwnd_, &r);
        place(r.top);
        if (lampOn_ && !sizing_) updateHover(lastMouse_);   // another picture is under the mouse now
    } else {
        render(0);
    }
}

void Picker::changeColumns(int n) {
    n = std::clamp(n, kMinColumns, kMaxColumns);
    if (n == columns_) return;
    setColumns(n);
    if (onColumns) onColumns(n);
}

void Picker::slideTo(int x) {
    float t = std::clamp((float(x) - trackL_) / std::max(1.0f, trackR_ - trackL_), 0.0f, 1.0f);
    changeColumns(kMaxColumns - int(std::lround(t * (kMaxColumns - kMinColumns))));
}

void Picker::toggleNames() {
    setNames(!names_);
    if (onNames) onNames(names_);
}

Picker::Layout Picker::computeLayout(const MONITORINFO& mi, UINT dpi) const {
    Layout l;
    l.dpi = int(dpi);
    l.s = dpi / 96.0f;
    auto px = [&](float v) { return int(std::lround(v * l.s)); };
    l.gap = px(16);
    l.pad = px(20);
    l.labelH = names_ ? px(26) : 0;
    l.searchH = px(58);
    l.headH = l.searchH + px(34);
    int mw = int((mi.rcWork.right - mi.rcWork.left) * 0.94), mh = int((mi.rcWork.bottom - mi.rcWork.top) * 0.92);
    // The window is as wide as four medium pictures, or fewer on a small screen. The chosen size only divides it differently.
    int medium = std::clamp((mw - 2 * l.pad + l.gap) / (px(256) + l.gap), 1, 4);
    int width = medium * px(256) + (medium - 1) * l.gap;
    l.cols = std::max(1, int(std::lround(columns_ * medium / 4.0)));
    l.tileW = (width - (l.cols - 1) * l.gap) / l.cols;
    l.tileH = int(std::lround(l.tileW * 9 / 16.0));
    int below = names_ ? l.labelH + px(8) : l.gap;
    l.rowH = l.tileH + below;
    // Only as tall as the folder needs. A search does not change the height, the window would jump while typing.
    int needed = (int(items_.size()) + l.cols - 1) / l.cols;
    int room = std::min(mh - l.headH - l.pad, 4 * (px(144) + below));
    l.rows = std::max(1, std::min(needed, room / l.rowH));
    l.w = 2 * l.pad + width;
    l.viewH = l.rows * l.rowH;
    l.h = l.headH + l.pad + l.viewH;
    if (settings_) l.h = std::max(l.h, l.headH + px(9 * 40 + 70));   // room for all settings
    return l;
}

void Picker::applyLayout(const Layout& l) {
    bool dpiChanged = l.dpi != lay_.dpi, sizeChanged = l.tileW != lay_.tileW || l.tileH != lay_.tileH;
    lay_ = l;
    SetWindowPos(hwnd_, nullptr, 0, 0, l.w, l.h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    corners_.Reset();
    if (gfx_ && !gfx_.resize(l.w, l.h)) dropGfx();
    if (dpiChanged) {
        auto fmt = [&](float size, DWRITE_TEXT_ALIGNMENT a, ComPtr<IDWriteTextFormat>& f) {
            f.Reset();
            dw_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, size * l.s, L"", &f);
            if (!f) return;
            f->SetTextAlignment(a);
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            ComPtr<IDWriteInlineObject> dots;
            DWRITE_TRIMMING t{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            if (SUCCEEDED(dw_->CreateEllipsisTrimmingSign(f.Get(), &dots))) f->SetTrimming(&t, dots.Get());
        };
        fmt(12.5f, DWRITE_TEXT_ALIGNMENT_CENTER, fLabel_);
        fmt(18, DWRITE_TEXT_ALIGNMENT_LEADING, fSearch_);
        fmt(13, DWRITE_TEXT_ALIGNMENT_TRAILING, fInfo_);
        releaseThumbs(true);
        for (auto& t : tabs_) t.text.Reset();
        for (auto& c : cells_) c.layout.Reset();
    }
    if (sizeChanged) {
        for (auto& it : items_) {   // the old thumbnail is shown stretched until the new one is there
            it->label.Reset();
            if (it->state == State::Ready) it->state = State::None;
        }
    }
    if (dpiChanged || sizeChanged) prefetchAll();
    select(sel_, true);
}

D2D1_POINT_2F Picker::tilePos(int i) const {
    return {float(lay_.pad + i % lay_.cols * (lay_.tileW + lay_.gap)), float(i / lay_.cols * lay_.rowH)};
}

float Picker::maxScroll() const {
    int rows = (int(view_.size()) + lay_.cols - 1) / lay_.cols;
    return float(std::max(0, rows * lay_.rowH - lay_.viewH));
}

void Picker::scrollTo(float y, bool snap) {
    scrollTarget_ = std::clamp(y, 0.0f, maxScroll());
    if (snap) scroll_ = scrollTarget_;
}

void Picker::select(int i, bool snap) {
    byMouse_ = false;
    sel_ = view_.empty() ? 0 : std::clamp(i, 0, int(view_.size()) - 1);
    float top = float(sel_ / lay_.cols * lay_.rowH), y = std::clamp(scrollTarget_, 0.0f, maxScroll());
    if (top < y) y = top;
    if (top + lay_.rowH > y + lay_.viewH) y = top + lay_.rowH - lay_.viewH;
    scrollTo(y, snap);
    requestThumbs();
    invalidate();
    if (previewing_ && !view_.empty() && view_[sel_]->f.key != previewKey_) startPreview(sel_);
}

// Only buttons that are drawn right now can be hit.
Picker::Part Picker::overPart(POINT p, int i) const {
    if (i < 0) return NoPart;
    auto t = tilePos(i);
    float x = (p.x - t.x) / lay_.s, y = (p.y - (lay_.headH + lay_.pad / 2 + t.y - std::round(scroll_))) / lay_.s;
    if (x < 0 || y < 0 || y >= 36) return NoPart;
    bool shown = i == hover_ || i == sel_;
    if (x < 33) return shown || view_[i]->fav ? StarPart : NoPart;
    return x < 64 && shown ? EyePart : NoPart;
}

int Picker::overButton(POINT p) const {
    auto in = [&](const D2D1_RECT_F& r) { return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom; };
    for (int b = FolderBtn; b < BtnCount; ++b)
        if (in(btn_[b])) return b;
    if (settings_) {
        for (size_t i = 0; i < cells_.size(); ++i)
            if (cells_[i].kind != Fixed && in(cells_[i].rc)) return CellBtn + int(i);
        return NoBtn;
    }
    for (size_t i = 0; i < dots_.size(); ++i)
        if (in(dotRc_[i])) return DotBtn + int(i);
    for (size_t i = 0; i < tabs_.size(); ++i)
        if (in(tabs_[i].rc)) return TabBtn + int(i);
    return NoBtn;
}

void Picker::updateHover(POINT p) {
    int b = overButton(p);
    int h = b ? -1 : hitTest(p);
    bool changed = h != hover_ || b != hot_;
    hover_ = h;
    hot_ = b;
    if (h >= 0 && h != sel_ && !previewing_) {   // the highlight follows the mouse, without scrolling
        sel_ = h;
        byMouse_ = true;
    }
    Part part = overPart(p, h);
    if (changed || part != part_) invalidate();
    part_ = part;
}

void Picker::click(int b) {
    if (!status_.empty()) { status_.clear(); invalidate(); }
    if (b == FolderBtn && onChooseFolder) onChooseFolder();
    if (b == NamesBtn) toggleNames();
    if (b == RandomBtn) pickRandom(false);
    if (b == UndoBtn) undo();
    if (b == SortBtn) changeSort();
    if (b == GearBtn) openSettings(!settings_);
    if (b == UpdateBtn) startUpdate();
    if (b >= CellBtn && b < DotBtn) {
        const Cell& c = cells_[size_t(b - CellBtn)];
        focusRow_ = -1;
        activate(c.id, c.value);
    }
    if (b >= TabBtn) setTab(tabs_[size_t(b - TabBtn)].name);
    else if (b >= DotBtn) setHue(dots_[size_t(b - DotBtn)]);
}

// ---------------------------------------------------------------- Tabs, colors, order

void Picker::setUpdate(std::wstring version) {
    update_ = std::move(version);
    updating_ = false;
    invalidate();
}

void Picker::startUpdate() {
    if (update_.empty() || updating_ || !cfg_.updates) return;
    updating_ = true;
    invalidate();
    if (onUpdate) onUpdate();
}

void Picker::refilter() {
    applyFilter(true);
    selectCurrent();   // or the first picture
    openMs_ = 0;       // the pictures settle into place as when opening
}

void Picker::setTab(const std::wstring& name) {
    if (name == tab_) return;
    tab_ = name;
    refilter();
}

void Picker::nextTab(int step) {
    if (tabs_.empty()) return;
    int n = int(tabs_.size()), i = 0;
    while (i < n - 1 && tabs_[size_t(i)].name != tab_) ++i;
    setTab(std::wstring(tabs_[size_t((i + step + n) % n)].name));
}

// The same color again shows all pictures.
void Picker::setHue(int hue) {
    hue_ = hue == hue_ ? -1 : hue;
    refilter();
}

void Picker::setSort(Sort s) {
    if (s == sort_) return;
    sort_ = s;
    sortItems();
    if (visible_) {
        applyFilter(true);   // show the start of the new order
        openMs_ = 0;
    } else {
        applyFilter(false);
        selectCurrent();
    }
}

void Picker::changeSort() {
    setSort(sort_ == Sort::Name ? Sort::Newest : sort_ == Sort::Newest ? Sort::Used : Sort::Name);
    if (onSort) onSort(sort_);
}


// Highlight color: the strongest color of the picture, bright enough to stand out from the background.
uint32_t Picker::ringColor(const Item* it) const {
    if (!colorLight_ || !it || !it->color.accent) return cText;
    uint32_t c = it->color.accent;
    int max = std::max({int(c >> 16 & 255), int(c >> 8 & 255), int(c & 255), 1});
    float k = (cDark ? 255.0f : 165.0f) / float(max);
    auto part = [&](int s) { return uint32_t(std::min(255.0f, float((c >> s) & 255) * k)) << s; };
    c = part(16) | part(8) | part(0);
    return cDark ? mix(c, 0xFFFFFF, 0.18f) : c;
}

void Picker::rebuildDots() {
    int all = 0;
    for (auto& it : items_) all |= it->color.hues;
    dots_.clear();
    for (int h = 0; h < HueCount; ++h)
        if (all >> h & 1) dots_.push_back(h);
}

void Picker::saveColors() {
    if (byKey_.empty() || !onSave) return;
    std::vector<std::wstring> lines;
    for (auto& [key, it] : byKey_) {   // only this folder, like the thumbnails
        if (!it->analyzed) continue;
        wchar_t b[48];
        swprintf(b, 48, L"%016llx %02x %06x", static_cast<unsigned long long>(key), unsigned(it->color.hues), unsigned(it->color.accent));
        lines.push_back(b);
    }
    onSave(dataDir + L"\\colors.txt", std::move(lines));
}

int Picker::hitTest(POINT p) const {
    if (settings_) return -1;
    int top = lay_.headH + lay_.pad / 2;
    if (p.y < top || p.x < lay_.pad || p.y >= top + lay_.viewH) return -1;
    int c = (p.x - lay_.pad) / (lay_.tileW + lay_.gap), cx = (p.x - lay_.pad) % (lay_.tileW + lay_.gap);
    int y = p.y - top + int(std::lround(scroll_));
    if (c >= lay_.cols || cx >= lay_.tileW || y % lay_.rowH >= lay_.tileH + lay_.labelH) return -1;
    int i = y / lay_.rowH * lay_.cols + c;
    return i < int(view_.size()) ? i : -1;
}

// ---------------------------------------------------------------- Data

void Picker::setFiles(std::vector<FileEntry> files, std::wstring folder) {
    bool switched = folder != folder_;
    folder_ = std::move(folder);
    uint64_t selKey = sel_ < int(view_.size()) ? view_[sel_]->f.key : 0;
    std::unordered_map<uint64_t, ItemPtr> next;
    items_.clear();
    items_.reserve(files.size());
    for (auto& f : files) {
        ItemPtr it;
        if (auto o = byKey_.find(f.key); o != byKey_.end()) {
            it = o->second;
        } else {
            it = std::make_shared<Item>();
            it->stem = f.name.substr(0, f.name.rfind(L'.'));
            it->lower = toLower(f.name);
            it->f = std::move(f);
        }
        it->order = int(items_.size());
        std::wstring path = toLower(it->f.path);
        it->fav = favs_.count(path) != 0;
        if (auto u = uses_.find(path); u != uses_.end()) it->uses = u->second;
        if (auto c = colors_.find(it->f.key); c != colors_.end()) { it->color = c->second; it->analyzed = true; }
        next[it->f.key] = it;
        items_.push_back(std::move(it));
    }
    byKey_ = std::move(next);
    std::vector<std::wstring> names;
    for (auto& it : items_)
        if (!it->f.tab.empty()) names.push_back(it->f.tab);
    std::sort(names.begin(), names.end(), [](auto& a, auto& b) {
        int c = StrCmpLogicalW(a.c_str(), b.c_str());
        return c ? c < 0 : a < b;
    });
    names.erase(std::unique(names.begin(), names.end()), names.end());
    if (switched || std::find(names.begin(), names.end(), tab_) == names.end()) tab_.clear();
    if (switched) hue_ = -1;
    hot_ = NoBtn;   // may point to a tab that is gone
    tabs_.clear();
    if (!names.empty()) tabs_.push_back({});
    for (auto& n : names) tabs_.push_back({n, nullptr, 0, {}});
    rebuildDots();
    sortItems();
    applyFilter(false);
    if (Layout l = computeLayout(mi_, UINT(lay_.dpi)); l.h != lay_.h) {
        applyLayout(l);
        if (visible_) place();
    }
    int s = sel_;
    for (size_t i = 0; i < view_.size(); ++i)
        if (view_[i]->f.key == selKey) s = int(i);
    readCurrent();
    if (visible_ && !switched) select(s, true);
    else selectCurrent();
    prefetchAll();
    autoCheck();
}

void Picker::sortItems() {
    std::sort(items_.begin(), items_.end(), [this](auto& a, auto& b) {
        if (a->fav != b->fav) return a->fav;
        if (sort_ == Sort::Newest && a->f.added != b->f.added) return a->f.added > b->f.added;
        if (sort_ == Sort::Used && a->uses != b->uses) return a->uses > b->uses;
        return a->order < b->order;
    });
}

void Picker::toggleFavorite(int i) {
    if (i < 0 || i >= int(view_.size())) return;
    Item& it = *view_[i];
    it.fav = !it.fav;
    std::wstring path = toLower(it.f.path);
    it.pop = 0;
    if (it.fav) favs_.insert(path);
    else favs_.erase(path);
    resort_ = true;   // the order stays as it is until the window closes, so nothing jumps away
    std::vector<std::wstring> lines(favs_.begin(), favs_.end());
    std::sort(lines.begin(), lines.end());
    if (onSave) onSave(dataDir + L"\\favorites.txt", std::move(lines));
    invalidate();
}

void Picker::applyFilter(bool resetSelection) {
    // All words must match, in any order.
    std::vector<std::wstring> words;
    std::wstring f = toLower(filter_);
    for (size_t p = 0; p < f.size();) {
        size_t e = std::min(f.find(L' ', p), f.size());
        if (e > p) words.push_back(f.substr(p, e - p));
        p = e + 1;
    }
    view_.clear();
    for (auto& it : items_)
        if ((tab_.empty() || it->f.tab == tab_) && (hue_ < 0 || (it->color.hues >> hue_ & 1)) && std::all_of(words.begin(), words.end(), [&](auto& w) { return it->lower.find(w) != std::wstring::npos; }))
            view_.push_back(it);
    hover_ = -1;
    if (resetSelection) {
        scroll_ = scrollTarget_ = 0;
        select(0, true);
    }
}

void Picker::prefetchAll() {
    std::vector<ThumbJob> jobs;
    std::vector<uint64_t> keys;
    for (auto& it : items_) keys.push_back(it->f.key);
    if (!keys.empty()) {   // copies from other folders that Windows or the undo history still refer to
        if (inUse_) keys.push_back(inUse_);
        for (auto& p : history_)
            if (uint64_t k = copyKey(p)) keys.push_back(k);
    }
    screen_ = {};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR, HDC, LPRECT r, LPARAM p) -> BOOL {
        auto& s = *reinterpret_cast<SIZE*>(p);
        s.cx = std::max(s.cx, r->right - r->left);
        s.cy = std::max(s.cy, r->bottom - r->top);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&screen_));
    for (auto& it : items_)
        if (it->state == State::None || it->state == State::Queued) jobs.push_back(thumbJob(*it));
    // After the thumbnails; not for very large folders, the cache would grow to several GB.
    if (items_.size() <= kMaxScreenCopies)
        for (auto& it : items_)
            if (it->state != State::Broken) jobs.push_back({it->f.key, it->f.path, int(screen_.cx), int(screen_.cy), true});
    pool_.setCold(std::move(jobs), std::move(keys));
}

ThumbJob Picker::thumbJob(const Item& it) const {
    return {it.f.key, it.f.path, lay_.tileW, lay_.tileH, false, !it.analyzed, int(screen_.cx), int(screen_.cy)};
}

void Picker::requestThumbs() {
    for (uint64_t k : pool_.cancelHot())
        if (auto it = byKey_.find(k); it != byKey_.end() && it->second->state == State::Queued)
            it->second->state = State::None;
    if (view_.empty()) return;

    int first = int(std::min(scroll_, scrollTarget_)) / lay_.rowH, last = int(std::max(scroll_, scrollTarget_) + lay_.viewH) / lay_.rowH;
    int target = int(scrollTarget_) / lay_.rowH;
    // On long jumps load only the destination, not everything in between.
    if (last - first > lay_.rows * 3) { first = target; last = target + lay_.rows; }
    if (visible_) { first -= 1; last += 1; }
    std::vector<ThumbJob> jobs;
    for (int i = std::max(0, first * lay_.cols); i < std::min(int(view_.size()), (last + 1) * lay_.cols); ++i) {
        auto& it = view_[i];
        if (it->state != State::None) continue;
        it->state = State::Queued;
        jobs.push_back(thumbJob(*it));
    }
    if (!jobs.empty()) pool_.setHot(std::move(jobs), 8 * lay_.s);
}

void Picker::onThumbs() {
    bool colors = false, outdated = false;
    for (auto& r : pool_.takeResults()) {
        if (r.preview) { showPreview(std::move(r)); continue; }
        auto f = byKey_.find(r.key);
        if (f == byKey_.end()) continue;
        Item& it = *f->second;
        if (r.analyzed) {
            colors_[r.key] = it.color = r.color;
            it.analyzed = colors = true;
        }
        if (r.colorOnly) continue;
        if (r.status == ThumbResult::Broken) {
            it.state = State::Broken;
        } else if (r.status == ThumbResult::Busy) {
            it.state = State::None;
            if (++it.busyTries < 40) SetTimer(hwnd_, kRetryTimer, 400, nullptr);
            else it.state = State::Broken;
        } else if (r.w != lay_.tileW || r.h != lay_.tileH) {   // the picture size was changed in the meantime
            it.state = State::None;
            outdated = true;
        } else if (!ensureGfx()) {
            it.state = State::None;
        } else {
            D2D1_BITMAP_PROPERTIES1 p{};
            p.pixelFormat = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
            p.dpiX = p.dpiY = 96;
            it.fade = visible_ && !it.bmp ? 0.0f : 1.0f;
            it.bmp.Reset();
            gfx_.dc()->CreateBitmap({UINT32(r.w), UINT32(r.h)}, r.px.data(), r.w * 4, &p, &it.bmp);
            it.state = it.bmp ? State::Ready : State::None;
        }
    }
    if (outdated) requestThumbs();
    if (colors) {
        rebuildDots();
        SetTimer(hwnd_, kColorTimer, 1500, nullptr);   // saved once when no more are coming in
        if (hue_ >= 0) {   // more pictures of the chosen color
            uint64_t key = sel_ < int(view_.size()) ? view_[sel_]->f.key : 0;
            applyFilter(false);
            for (size_t i = 0; i < view_.size(); ++i)
                if (view_[i]->f.key == key) sel_ = int(i);
            requestThumbs();
        }
    }
    invalidate();
    // Limit memory: drop thumbnails that are far away.
    size_t n = 0;
    for (auto& it : items_) n += it->bmp != nullptr;
    if (n > size_t(lay_.cols * lay_.rows * 8)) releaseThumbs(false);
}

// all=false keeps the pictures around the current position.
void Picker::releaseThumbs(bool all) {
    int margin = visible_ ? lay_.rows * 2 : 0;
    int first = (int(scrollTarget_) / lay_.rowH - margin) * lay_.cols;
    int last = (int(scrollTarget_ + lay_.viewH - 1) / lay_.rowH + margin + 1) * lay_.cols;
    std::unordered_map<Item*, int> pos;
    if (!all)
        for (int i = std::max(0, first); i < std::min(last, int(view_.size())); ++i) pos[view_[i].get()] = i;
    for (auto& it : items_) {
        if (pos.count(it.get())) continue;
        it->bmp.Reset();
        it->label.Reset();
        if (it->state == State::Ready) it->state = State::None;
    }
}

void Picker::setStatus(std::wstring s) {
    status_ = std::move(s);
    invalidate();
}

void Picker::readCurrent() {
    wchar_t p[1024] = L"";
    DWORD n = sizeof p;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"WallPaper", RRF_RT_REG_SZ, nullptr, p, &n) != ERROR_SUCCESS) p[0] = 0;
    setCurrent(p);
}

void Picker::setCurrent(const std::wstring& path) {
    wallpaper_ = path;
    current_ = 0;
    inUse_ = copyKey(path);
    if (byKey_.count(inUse_)) current_ = inUse_;
    for (auto& it : items_)
        if (!_wcsicmp(it->f.path.c_str(), path.c_str())) current_ = it->f.key;
}

void Picker::selectCurrent() {
    int s = 0;
    for (size_t i = 0; i < view_.size(); ++i)
        if (view_[i]->f.key == current_) s = int(i);
    select(s, true);
}

void Picker::pick(int i) {
    if (i < 0 || i >= int(view_.size())) return;
    if (view_[i]->state == State::Broken) {
        setStatus(tr(L"This file is not a readable picture", L"Diese Datei ist kein lesbares Bild"));
        return;
    }
    if (chooseFor_) { chosen(view_[i]->f.path); return; }
    std::wstring original = view_[i]->f.path;
    view_[i]->uses = ++uses_[toLower(original)];
    if (sort_ == Sort::Used) resort_ = true;
    std::vector<std::wstring> lines;
    for (auto& [p, n] : uses_) lines.push_back(std::to_wstring(n) + L"\t" + p);
    if (onSave) onSave(dataDir + L"\\usage.txt", std::move(lines));
    std::wstring path = remember(original, view_[i]->f.key);
    autoDone();   // the user's choice stays until the next automatic change
    hide(true);
    if (onPick) onPick(path);
}

std::wstring Picker::remember(const std::wstring& original, uint64_t key) {
    std::wstring path = key ? pool_.screenCopy(key, screen_.cx, screen_.cy) : L"";
    if (path.empty()) path = original;
    // Remember the old one for undo. Windows overwrites TranscodedWallpaper itself, so that one cannot be restored.
    const wchar_t* old = wcsrchr(wallpaper_.c_str(), L'\\');
    if (old && _wcsicmp(old + 1, L"TranscodedWallpaper") && _wcsicmp(wallpaper_.c_str(), path.c_str()) && (!key || current_ != key)) {
        history_.push_back(wallpaper_);
        if (history_.size() > kMaxHistory) history_.erase(history_.begin());
        if (onSave) onSave(dataDir + L"\\history.txt", history_);
    }
    setCurrent(path);
    return path;
}

size_t Picker::randomIndex(size_t n) {
    static std::mt19937 rng{std::random_device{}()};
    return std::uniform_int_distribution<size_t>(0, n - 1)(rng);
}

// The window stays open, so several steps back are possible.
void Picker::undo() {
    size_t before = history_.size();
    std::wstring path;
    while (path.empty() && !history_.empty()) {
        if (_wcsicmp(history_.back().c_str(), wallpaper_.c_str()) && GetFileAttributesW(history_.back().c_str()) != INVALID_FILE_ATTRIBUTES)
            path = history_.back();
        history_.pop_back();   // files that no longer exist are skipped
    }
    if (history_.size() != before && onSave) onSave(dataDir + L"\\history.txt", history_);
    if (path.empty()) {
        setStatus(tr(L"No earlier wallpaper", L"Kein früheres Hintergrundbild"));
        return;
    }
    setCurrent(path);
    autoDone();
    selectCurrent();
    undoA_ = 0;
    if (onPick) onPick(path);
}

void Picker::pickRandom(bool favorites) {
    std::vector<int> ok;
    for (int i = 0; i < int(view_.size()); ++i)
        if (view_[i]->state != State::Broken && view_[i]->f.key != current_ && (view_[i]->fav || !favorites)) ok.push_back(i);
    if (ok.empty()) {
        if (favorites) setStatus(tr(L"No other favorites (Ctrl+F)", L"Keine weiteren Favoriten (Strg+F)"));
        return;
    }
    int i = ok[randomIndex(ok.size())];
    select(i);
    pick(i);
}

// ---------------------------------------------------------------- Preview

LRESULT CALLBACK Picker::previewProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* p = reinterpret_cast<Picker*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (m) {
        case WM_ERASEBKGND: return 1;
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_SETCURSOR: SetCursor(nullptr); return TRUE;
        case WM_LBUTTONUP:
        case WM_RBUTTONUP: if (p) p->endPreview(); return 0;
        case WM_MOUSEWHEEL: if (p) p->select(p->sel_ + (GET_WHEEL_DELTA_WPARAM(w) < 0 ? 1 : -1)); return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            if (p && !p->shown_.px.empty()) {
                const auto& r = p->shown_;
                BITMAPINFO bi{};
                bi.bmiHeader = {sizeof(BITMAPINFOHEADER), r.w, -r.h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
                SetDIBitsToDevice(dc, 0, 0, DWORD(r.w), DWORD(r.h), 0, 0, 0, UINT(r.h), r.px.data(), &bi, DIB_RGB_COLORS);
            }
            EndPaint(h, &ps);
            return 0;
        }
    }
    return DefWindowProcW(h, m, w, l);
}

void Picker::startPreview(int i) {
    if (!visible_ || settings_ || i < 0 || i >= int(view_.size())) return;
    if (view_[i]->state == State::Broken) {
        setStatus(tr(L"This file is not a readable picture", L"Diese Datei ist kein lesbares Bild"));
        return;
    }
    previewing_ = true;
    previewKey_ = view_[i]->f.key;
    previewT0_ = nowMs();
    std::wstring path = pool_.screenCopy(previewKey_, screen_.cx, screen_.cy);   // much faster to decode than a large original
    if (path.empty()) path = view_[i]->f.path;
    pool_.setPreview({previewKey_, path, int(mi_.rcMonitor.right - mi_.rcMonitor.left), int(mi_.rcMonitor.bottom - mi_.rcMonitor.top)});
}

void Picker::showPreview(ThumbResult&& r) {
    int w = mi_.rcMonitor.right - mi_.rcMonitor.left, h = mi_.rcMonitor.bottom - mi_.rcMonitor.top;
    if (!previewing_ || r.key != previewKey_ || r.status != ThumbResult::Ok || r.w != w || r.h != h) return;
    if (!preview_) {
        auto inst = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(hwnd_, GWLP_HINSTANCE));
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = previewProc;
        wc.hInstance = inst;
        wc.lpszClassName = L"WallblinkPreview";
        RegisterClassExW(&wc);
        preview_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_POPUP, mi_.rcMonitor.left,
                                   mi_.rcMonitor.top, w, h, nullptr, nullptr, inst, nullptr);
        if (!preview_) return;
        SetWindowLongPtrW(preview_, GWLP_USERDATA, LONG_PTR(this));
        BOOL on = TRUE;
        DwmSetWindowAttribute(preview_, DWMWA_TRANSITIONS_FORCEDISABLED, &on, sizeof on);
    }
    shown_ = std::move(r);
    bool first = !IsWindowVisible(preview_);
    BOOL cloak = TRUE;
    if (first) {   // stays invisible until the picture is painted, otherwise it could flash black
        DwmSetWindowAttribute(preview_, DWMWA_CLOAK, &cloak, sizeof cloak);
        SetWindowPos(preview_, HWND_TOPMOST, mi_.rcMonitor.left, mi_.rcMonitor.top, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    InvalidateRect(preview_, nullptr, FALSE);
    UpdateWindow(preview_);
    GdiFlush();
    cloak = FALSE;
    if (first) DwmSetWindowAttribute(preview_, DWMWA_CLOAK, &cloak, sizeof cloak);
    logf("preview %.1f ms", nowMs() - previewT0_);
}

void Picker::endPreview() {
    bool mouse = std::exchange(previewMouse_, false);
    previewing_ = false;
    pool_.cancelPreview();
    if (preview_) ShowWindow(preview_, SW_HIDE);
    shown_ = {};
    if (mouse && GetCapture() == hwnd_) ReleaseCapture();
}

// ---------------------------------------------------------------- Input

void Picker::onKey(WPARAM vk) {
    int page = lay_.rows * lay_.cols, n = int(view_.size());
    if (!status_.empty()) { status_.clear(); invalidate(); }
    if (vk >= VK_PRIOR && vk <= VK_DOWN) {
        typing_ = false;
        lampOn_ = false;
        hover_ = -1;
        part_ = NoPart;
    }
    switch (vk) {
        case VK_ESCAPE:
            if (previewing_) endPreview();
            else if (chooseFor_) openSettings(true);
            else hide(true);
            break;
        case VK_RETURN: pick(sel_); break;
        case VK_LEFT: select(sel_ - 1); break;
        case VK_RIGHT: select(sel_ + 1); break;
        case VK_UP: if (sel_ >= lay_.cols) select(sel_ - lay_.cols); break;
        case VK_DOWN: if (sel_ / lay_.cols < (n - 1) / lay_.cols) select(sel_ + lay_.cols); break;
        case VK_PRIOR: select(sel_ - page); break;
        case VK_NEXT: select(sel_ + page); break;
        case VK_HOME: select(0); break;
        case VK_END: select(n - 1); break;
        case 'O':
            if (ctrlDown() && onChooseFolder) onChooseFolder();
            break;
        case 'R':
            if (ctrlDown() && filter_.empty()) pickRandom(GetKeyState(VK_SHIFT) < 0);
            break;
        case 'F':
            if (ctrlDown()) toggleFavorite(sel_);
            break;
        case 'U':
            if (ctrlDown()) startUpdate();
            break;
        case 'N':
            if (ctrlDown()) toggleNames();
            break;
        case 'Z':
            if (ctrlDown()) undo();
            break;
        case 'S':
            if (ctrlDown()) changeSort();
            break;
        case VK_OEM_COMMA:
            if (ctrlDown()) openSettings(!settings_);
            break;
        case VK_TAB: nextTab(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); break;
        case VK_OEM_PLUS:
        case VK_ADD:
            if (ctrlDown()) changeColumns(columns_ - 1);
            break;
        case VK_OEM_MINUS:
        case VK_SUBTRACT:
            if (ctrlDown()) changeColumns(columns_ + 1);
            break;
        case '0':
            if (ctrlDown()) changeColumns(kDefaultColumns);
            break;
        default:
            if (vk >= '1' && vk <= '9' && ctrlDown() && vk - '1' < dots_.size()) setHue(dots_[vk - '1']);
    }
}

void Picker::onChar(wchar_t c) {
    if (settings_) {
        if (c <= L' ' || c == 0x7F) return;
        openSettings(false);   // start searching right away
    }
    if (c == L' ' && !typing_) return;   // this Space is the preview key
    if (c == 0x7F) {   // Ctrl+Backspace: delete the last word
        while (!filter_.empty() && filter_.back() == L' ') filter_.pop_back();
        while (!filter_.empty() && filter_.back() != L' ') filter_.pop_back();
    } else if (c == L'\b') {
        if (filter_.empty()) return;
        bool low = IS_LOW_SURROGATE(filter_.back());
        filter_.pop_back();
        if (low && !filter_.empty()) filter_.pop_back();
    } else if (c >= 0x20 && filter_.size() < 200 && !(c == L' ' && filter_.empty())) {
        filter_ += c;
    } else {
        return;
    }
    typing_ = !filter_.empty();
    lampOn_ = false;
    status_.clear();
    applyFilter(true);
}

void Picker::setHardware(bool on) {
    hardware_ = on;
    dropGfx();
    requestThumbs();
    invalidate();
}

// ---------------------------------------------------------------- Drawing

bool Picker::ensureGfx() {
    if (gfx_) return true;
    if (!lay_.w) return false;
    double t = nowMs();
    if (!gfx_.create(hwnd_, lay_.w, lay_.h, hardware_) && !(hardware_ && gfx_.create(hwnd_, lay_.w, lay_.h, false))) {
        gfx_.release();
        return false;
    }
    gfx_.dc()->CreateSolidColorBrush(rgb(cText), &brush_);
    logf("device created in %.1f ms (hardware=%d)", nowMs() - t, hardware_);
    return true;
}

void Picker::buildCorners() {
    ComPtr<ID2D1GeometrySink> s;
    if (FAILED(gfx_.factory()->CreatePathGeometry(&corners_)) || FAILED(corners_->Open(&s))) return;
    float w = float(lay_.w), h = float(lay_.h), r = 12 * lay_.s;
    auto wedge = [&](D2D1_POINT_2F corner, D2D1_POINT_2F a, D2D1_POINT_2F b) {
        s->BeginFigure(corner, D2D1_FIGURE_BEGIN_FILLED);
        s->AddLine(a);
        s->AddArc({b, {r, r}, 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL});
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
    };
    wedge({0, 0}, {0, r}, {r, 0});
    wedge({w, 0}, {w - r, 0}, {w, r});
    wedge({w, h}, {w, h - r}, {w - r, h});
    wedge({0, h}, {r, h}, {0, h - r});
    s->Close();
}

void Picker::buildLight(uint32_t c0) {
    light_.Reset();
    lightColor_ = c0;
    const D2D1_GRADIENT_STOP stops[] = {{0, rgb(c0, 0.95f)}, {0.25f, rgb(c0, 0.75f)}, {0.5f, rgb(c0, 0.42f)}, {0.75f, rgb(c0, 0.14f)}, {1, rgb(c0, 0)}};
    ComPtr<ID2D1GradientStopCollection> c;
    ID2D1RenderTarget* rt = gfx_.dc();
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, UINT32(std::size(stops)), D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &c)))
        rt->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({0, 0}, {0, 0}, 1, 1), c.Get(), &light_);
}

void Picker::dropGfx() {
    for (auto& it : items_) {
        it->bmp.Reset();
        if (it->state == State::Ready) it->state = State::None;
    }
    brush_.Reset();
    corners_.Reset();
    icons_.reset();
    light_.Reset();
    gfx_.release();
}

void Picker::render(UINT sync) {
    double t = nowMs();
    float dt = lastFrame_ ? float(std::min(t - lastFrame_, 50.0)) / 1000 : 1 / 165.0f;
    if (visible_ && lastFrame_) frameTimes_.push_back(float(t - lastFrame_));
    lastFrame_ = t;
    dirty_ = false;

    // Time-based animation, independent of the refresh rate.
    bool anim = false;
    auto ease = [&](float& v, float target, float speed) {
        float d = target - v;
        if (std::fabs(d) < 0.4f) { v = target; return; }
        v += d * (1 - std::exp(-dt * speed));
        anim = true;
    };
    float before = scroll_;
    ease(scroll_, scrollTarget_, 17);
    if (scroll_ != before && lampOn_ && visible_) updateHover(lastMouse_);   // another picture moved under the mouse
    // Moves v towards target; ms = time for the whole way. Without animations it is there at once.
    auto step = [&](float& v, float target, float ms) {
        if (v == target) return;
        float d = !visible_ || !animate_ ? 1 : dt * 1000 / ms;
        v = v < target ? std::min(target, v + d) : std::max(target, v - d);
        anim |= v != target;
    };
    // The highlight jumps to the new picture at once and fades out quickly on the old one.
    const Item* selected = view_.empty() ? nullptr : view_[sel_].get();
    for (int i = 0; i < int(view_.size()); ++i) {
        Item& it = *view_[i];
        if (i == sel_) {
            if (byMouse_) step(it.glow, 1, 90);   // the lamp already lights a part of the border, fill up the rest
            else it.glow = 1;
            if (selected != lastSel_) it.ring = byMouse_ ? 1.0f : 0.0f;
        } else {
            step(it.glow, 0, 110);
        }
        step(it.ring, 1, 190);
        step(it.hover, i == hover_ ? 1.0f : 0.0f, 90);
        step(it.pop, 1, 260);
    }
    lastSel_ = selected;
    if (uint32_t c = ringColor(selected); c != lampTo_) {   // the light takes on the color of the picture
        lampFrom_ = lampNow_;
        lampTo_ = c;
        lampMix_ = lampA_ > 0 ? 0.0f : 1.0f;
    }
    step(lampMix_, 1, 160);
    lampNow_ = mix(lampFrom_, lampTo_, lampMix_);
    for (int b = FolderBtn; b < BtnCount; ++b) step(hotA_[b], hot_ == b ? 1.0f : 0.0f, 100);
    if (hot_ || part_) step(tipA_, 1, 110);
    else tipA_ = 0;
    if (current_ != shownCurrent_) checkA_ = 0;
    shownCurrent_ = current_;
    step(lampA_, lampOn_ ? 1.0f : 0.0f, 180);
    step(checkA_, 1, 260);
    step(undoA_, 1, 320);
    step(settingsA_, 1, 140);
    step(labelA_, 1, 160);
    if (visible_ && openMs_ < 300) {   // last picture is in place after 224 ms
        openMs_ += animate_ ? dt * 1000 : 300;
        anim = true;
    }
    int first = std::max(0, int(scroll_) / lay_.rowH * lay_.cols);
    int last = std::min(int(view_.size()), (int(scroll_ + lay_.viewH) / lay_.rowH + 1) * lay_.cols);
    for (int i = first; i < last; ++i)
        if (view_[i]->bmp && view_[i]->fade < 1) {
            view_[i]->fade = std::min(1.0f, view_[i]->fade + dt * 8);
            anim = true;
        }

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!ensureGfx()) return;
        auto* dc = gfx_.dc();
        dc->BeginDraw();
        draw(dc);
        HRESULT hr = dc->EndDraw();
        // Keep the waitable's counter in step when drawing without waiting (while showing).
        if (!visible_ && gfx_.frameWaitable()) WaitForSingleObject(gfx_.frameWaitable(), 0);
        if (visible_) renderTimes_.push_back(float(nowMs() - t));
        if (SUCCEEDED(hr) && gfx_.present(sync)) break;
        logf("device lost, recreating");
        dropGfx();
        requestThumbs();
    }
    if (anim) dirty_ = true;
}

void Picker::draw(ID2D1DeviceContext* dc) {
    auto* b = brush_.Get();
    auto color = [&](uint32_t c, float a = 1) { b->SetColor(rgb(c, a)); return b; };
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    dc->Clear(rgb(cBg));
    if (settings_) drawSettings(dc);
    else drawGrid(dc);
    drawHeader(dc);
    drawTip(dc);

    // Punch out the window corners
    if (!corners_) buildCorners();
    if (corners_) {
        dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
        dc->FillGeometry(corners_.Get(), color(0, 0));
        dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    }
}

void Picker::drawGrid(ID2D1DeviceContext* dc) {
    const auto& l = lay_;
    auto* b = brush_.Get();
    auto color = [&](uint32_t c, float a = 1) { b->SetColor(rgb(c, a)); return b; };
    float top = float(l.headH + l.pad / 2), r = 8 * l.s;
    float sc = std::round(scroll_);
    // Show whole rows only, no cut-off strip of the next one.
    dc->PushAxisAlignedClip({0, float(l.headH), float(l.w), top + l.viewH}, D2D1_ANTIALIAS_MODE_ALIASED);
    // Border around a picture, with a small gap so that it stands out from any color
    auto ring = [&](const D2D1_RECT_F& rc, ID2D1Brush* brush, float extra = 0) {
        float o = (3.5f + extra) * l.s;
        dc->DrawRoundedRectangle({{rc.left - o, rc.top - o, rc.right + o, rc.bottom + o}, r + o, r + o}, brush, 3 * l.s);
    };
    if (!light_ || lightColor_ != lampNow_) buildLight(lampNow_);
    const float reach = 200 * l.s;
    if (light_) {
        light_->SetCenter(lamp_);
        light_->SetRadiusX(reach);
        light_->SetRadiusY(reach);
    }
    int first = std::max(0, int(sc) / l.rowH * l.cols - l.cols);
    int last = std::min(int(view_.size()), (int(sc + l.h) / l.rowH + 1) * l.cols);
    for (int i = first; i < last; ++i) {
        Item& it = *view_[i];
        auto p = tilePos(i);
        D2D1_RECT_F rc{p.x, top + p.y - sc, p.x + l.tileW, top + p.y - sc + l.tileH};
        if (rc.top > l.h || rc.bottom + l.labelH < l.headH) continue;
        // While opening, the pictures settle into place one after the other, starting at the top left.
        float in = animate_ ? easeOut(std::clamp((openMs_ - 9 * (i % l.cols + std::max(0, i / l.cols - int(sc) / l.rowH))) / 170, 0.0f, 1.0f)) : 1;
        float grow = 0.93f + 0.07f * in, alpha = 0.55f + 0.45f * in;
        auto tf = D2D1::Matrix3x2F::Scale(grow, grow, {(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2});
        dc->SetTransform(tf);
        if (!it.bmp || it.fade < 1) dc->FillRoundedRectangle({rc, r, r}, color(cTile, alpha));
        if (it.bmp)
            dc->DrawBitmap(it.bmp.Get(), rc, it.fade * alpha, in < 1 || int(it.bmp->GetPixelSize().width) != l.tileW ? D2D1_BITMAP_INTERPOLATION_MODE_LINEAR : D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        else if (it.state == State::Broken) {
            const wchar_t* t = tr(L"Not readable", L"Nicht lesbar");
            dc->DrawText(t, UINT32(wcslen(t)), fLabel_.Get(), rc, color(cWarn));
        }
        if (light_ && lampA_ > 0 && it.glow < 1) {
            float dx = std::max({rc.left - lamp_.x, lamp_.x - rc.right, 0.0f}), dy = std::max({rc.top - lamp_.y, lamp_.y - rc.bottom, 0.0f});
            if (dx * dx + dy * dy < reach * reach) {
                light_->SetOpacity(lampA_ * alpha);
                ring(rc, light_.Get());
            }
        }
        if (it.glow > 0) ring(rc, color(ringColor(&it), it.glow * (0.4f + 0.6f * std::min(1.0f, it.ring * 2))), 6 * (1 - spring(it.ring)));
        if (it.f.key == current_) {   // check mark on the active wallpaper
            float x = rc.right - 19 * l.s, y = rc.top + 19 * l.s, k = spring(checkA_);
            dc->FillEllipse({{x, y}, 11 * l.s * k, 11 * l.s * k}, color(cText));
            icons_.draw(dc, Icon::Check, x, y, 13 * l.s * k, color(cBg), 3, false, tf);
        }
        float shown = i == sel_ ? 1 : it.hover;   // the buttons
        auto disc = [&](float x, float y, bool hot, float a) {
            dc->FillEllipse({{x, y}, 12 * l.s, 12 * l.s}, color(hot ? 0x505050 : 0x000000, (hot ? 0.95f : 0.6f) * a));
        };
        if (float a = it.fav ? 1 : shown; a > 0) {   // favorite, or the button to make it one
            float x = rc.left + 19 * l.s, y = rc.top + 19 * l.s, k = 0.4f + 0.6f * spring(it.pop);
            disc(x, y, i == hover_ && part_ == StarPart, a);
            icons_.draw(dc, Icon::Star, x, y, 14 * l.s * k, it.fav ? color(0xFFC83D) : color(0xFFFFFF, 0.95f * a), 2, it.fav, tf);
        }
        if (shown > 0 && it.state != State::Broken) {   // preview
            float x = rc.left + 48 * l.s, y = rc.top + 19 * l.s;
            disc(x, y, i == hover_ && part_ == EyePart, shown);
            icons_.draw(dc, Icon::Eye, x, y, 15 * l.s, color(0xFFFFFF, 0.95f * shown), 2, false, tf);
        }
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        if (!names_) continue;
        if (!it.label)
            dw_->CreateTextLayout(it.stem.c_str(), UINT32(it.stem.size()), fLabel_.Get(), float(l.tileW), float(l.labelH),
                                  &it.label);
        if (it.label) dc->DrawTextLayout({rc.left, rc.bottom + 3 * l.s}, it.label.Get(), color(i == sel_ ? cText : cDim, alpha * labelA_));
    }
    if (view_.empty()) {
        std::wstring t = items_.empty() && folder_ == starterDir
                             ? tr(L"Drawing the starter pictures\x2026", L"Startbilder werden gezeichnet\x2026")
                         : items_.empty()
                             ? tr(L"No pictures in ", L"Keine Bilder in ") + folder_ +
                                   tr(L"  \x2013  choose another folder at the top right", L"  \x2013  oben rechts einen anderen Ordner wählen")
                             : tr(L"No match", L"Kein Treffer");
        dc->DrawText(t.c_str(), UINT32(t.size()), fLabel_.Get(),
                     D2D1_RECT_F{float(l.pad), float(l.headH), float(l.w - l.pad), float(l.h)}, color(cDim));
    }
    if (float ms = maxScroll(); ms > 0) {
        float track = float(l.viewH), len = std::max(30 * l.s, track * l.viewH / (ms + l.viewH));
        float y = top + (track - len) * scroll_ / ms, x = l.w - 8 * l.s;
        dc->FillRoundedRectangle({{x, y, x + 3 * l.s, y + len}, 1.5f * l.s, 1.5f * l.s}, color(cDim, 0.6f));
    }
    dc->PopAxisAlignedClip();
}

// Search bar and buttons
void Picker::drawHeader(ID2D1DeviceContext* dc) {
    const auto& l = lay_;
    auto* b = brush_.Get();
    auto color = [&](uint32_t c, float a = 1) { b->SetColor(rgb(c, a)); return b; };
    dc->FillRectangle({0, 0, float(l.w), float(settings_ ? l.searchH : l.headH)}, color(cBg));
    if (settings_) btn_[SizeBtn] = btn_[SortBtn] = {};
    else drawBar(dc);
    float cy = l.searchH / 2.0f;
    icons_.draw(dc, Icon::Search, l.pad + 10 * l.s, cy, 19 * l.s, color(cDim));

    // Button with the current folder; a click opens the folder dialog
    std::wstring leaf = folder_.substr(folder_.find_last_of(L'\\') + 1);
    if (leaf.empty()) leaf = folder_;
    if (folder_ == starterDir) leaf = tr(L"Starter pictures", L"Startbilder");
    ComPtr<IDWriteTextLayout> ft;
    dw_->CreateTextLayout(leaf.c_str(), UINT32(leaf.size()), fInfo_.Get(), 200 * l.s, 32 * l.s, &ft);
    float fw = 0;
    if (ft) {
        ft->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        DWRITE_TEXT_METRICS m{};
        ft->GetMetrics(&m);
        fw = std::min(std::ceil(m.width), 200 * l.s);
    }
    float bh = 32 * l.s, right = float(l.w - l.pad);
    auto& gear = btn_[GearBtn] = {right - 36 * l.s, cy - bh / 2, right, cy + bh / 2};
    if (settings_ || hotA_[GearBtn] > 0) dc->FillRoundedRectangle({gear, 6 * l.s, 6 * l.s}, color(cSel, settings_ ? 1 : hotA_[GearBtn]));
    icons_.draw(dc, Icon::Gear, (gear.left + gear.right) / 2, cy, 18 * l.s, color(cText, 0.9f), 2, false, D2D1::Matrix3x2F::Identity(),
                settings_ ? 60 * easeOut(settingsA_) : 0);
    right = gear.left - 8 * l.s;
    auto& folderBtn = btn_[FolderBtn];
    folderBtn = {right - fw - 44 * l.s, cy - bh / 2, right, cy + bh / 2};
    dc->FillRoundedRectangle({folderBtn, 6 * l.s, 6 * l.s}, color(mix(cTile, cSel, hotA_[FolderBtn])));
    float ix = folderBtn.left + 12 * l.s;
    icons_.draw(dc, Icon::Folder, ix + 7.5f * l.s, cy, 17 * l.s, color(cText));
    if (ft) dc->DrawTextLayout({ix + 22 * l.s, folderBtn.top}, ft.Get(), color(cText));
    right = folderBtn.left - 8 * l.s;
    for (Btn k : {NamesBtn, RandomBtn, UndoBtn}) {
        btn_[k] = {};
        if (l.cols < 2) continue;   // no room next to the search
        btn_[k] = {right - 36 * l.s, cy - bh / 2, right, cy + bh / 2};
        right -= 40 * l.s;
        if (hotA_[k] > 0) dc->FillRoundedRectangle({btn_[k], 6 * l.s, 6 * l.s}, color(cSel, hotA_[k]));
        bool on = k == NamesBtn ? names_ : k == UndoBtn ? !history_.empty() : true;
        icons_.draw(dc, k == NamesBtn ? Icon::Names : k == RandomBtn ? Icon::Shuffle : Icon::Undo, (btn_[k].left + btn_[k].right) / 2, cy,
                    18 * l.s, color(cText, on ? 0.9f : 0.35f), 2, false, D2D1::Matrix3x2F::Identity(),
                    k == UndoBtn ? -120 * (1 - easeOut(undoA_)) : 0);
    }
    // Only there while a new version is waiting
    btn_[UpdateBtn] = {};
    if (!update_.empty() && cfg_.updates) {
        const wchar_t* text = updating_ ? tr(L"Updating\x2026", L"Wird aktualisiert\x2026") : tr(L"Restart to update", L"Neu starten und aktualisieren");
        ComPtr<IDWriteTextLayout> t;
        DWRITE_TEXT_METRICS m{};
        if (l.cols >= 3) dw_->CreateTextLayout(text, UINT32(wcslen(text)), fInfo_.Get(), 300 * l.s, bh, &t);   // otherwise only the icon
        if (t) { t->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING); t->GetMetrics(&m); }
        auto& rc = btn_[UpdateBtn] = {right - (t ? std::ceil(m.width) + 46 * l.s : 36 * l.s), cy - bh / 2, right, cy + bh / 2};
        dc->FillRoundedRectangle({rc, 6 * l.s, 6 * l.s}, color(cText, updating_ ? 0.6f : 0.88f + 0.12f * hotA_[UpdateBtn]));
        icons_.draw(dc, Icon::Update, rc.left + 18 * l.s, cy, 16 * l.s, color(cBg), 2.2f);
        if (t) dc->DrawTextLayout({rc.left + 33 * l.s, rc.top}, t.Get(), color(cBg));
        right = rc.left - 8 * l.s;
    }
    right -= 8 * l.s;

    float tx = l.pad + 30 * l.s, infoW = std::min(230 * l.s, l.w * 0.25f);
    D2D1_RECT_F box{tx, 0, std::max(tx, right - infoW), float(l.searchH)};
    float caret = tx;
    if (filter_.empty()) {
        const wchar_t* hint = chooseFor_ == 1   ? tr(L"Choose the picture for the day", L"Wähle das Bild für den Tag")
                              : chooseFor_ == 2 ? tr(L"Choose the picture for the night", L"Wähle das Bild für die Nacht")
                                                : tr(L"Search", L"Suchen");
        dc->DrawText(hint, UINT32(wcslen(hint)), fSearch_.Get(), {box.left + 4 * l.s, box.top, box.right, box.bottom}, chooseFor_ ? color(cText) : color(cDim, 0.8f));
    } else {
        ComPtr<IDWriteTextLayout> t;
        dw_->CreateTextLayout(filter_.c_str(), UINT32(filter_.size()), fSearch_.Get(), box.right - box.left, float(l.searchH), &t);
        if (t) {
            DWRITE_TEXT_METRICS m{};
            t->GetMetrics(&m);
            dc->DrawTextLayout({box.left, 0}, t.Get(), color(cText));
            caret += std::min(m.widthIncludingTrailingWhitespace, box.right - box.left) + l.s;
        }
    }
    dc->FillRectangle({caret, cy - 11 * l.s, caret + 1.5f * l.s, cy + 11 * l.s}, color(cText));

    if (!status_.empty())
        dc->DrawText(status_.c_str(), UINT32(status_.size()), fInfo_.Get(), D2D1_RECT_F{right - infoW, 0, right, float(l.searchH)},
                     color(cWarn));
}

// Second row: tabs on the left; colors, order and picture size on the right.
void Picker::drawBar(ID2D1DeviceContext* dc) {
    const auto& l = lay_;
    auto color = [&](uint32_t c, float a = 1) { brush_->SetColor(rgb(c, a)); return brush_.Get(); };
    const float s = l.s, bh = 28 * s, cy = l.searchH + 14 * s, y = cy - bh / 2;
    float right = float(l.w - l.pad);
    btn_[SizeBtn] = btn_[SortBtn] = {};

    if (l.w > 280 * s) {
        auto& rc = btn_[SizeBtn] = {right - 120 * s, y, right, y + bh};
        trackL_ = rc.left + 26 * s;
        trackR_ = rc.right - 32 * s;
        float a = 0.6f + 0.4f * hotA_[SizeBtn], x = trackL_ + (trackR_ - trackL_) * float(kMaxColumns - columns_) / (kMaxColumns - kMinColumns);
        icons_.draw(dc, Icon::Picture, rc.left + 11 * s, cy, 12 * s, color(cText, a));
        icons_.draw(dc, Icon::Picture, rc.right - 11 * s, cy, 18 * s, color(cText, a));
        dc->FillRoundedRectangle({{trackL_, cy - 1.5f * s, trackR_, cy + 1.5f * s}, 1.5f * s, 1.5f * s}, color(cSel));
        dc->FillEllipse({{x, cy}, 6 * s, 6 * s}, color(cText));
        right = rc.left - 10 * s;
    }
    if (l.w > 500 * s) {
        auto& rc = btn_[SortBtn] = {right - 126 * s, y, right, y + bh};
        if (hotA_[SortBtn] > 0) dc->FillRoundedRectangle({rc, 6 * s, 6 * s}, color(cSel, hotA_[SortBtn]));
        const wchar_t* t = sort_ == Sort::Newest ? tr(L"Newest", L"Neueste") : sort_ == Sort::Used ? tr(L"Most used", L"Meistgenutzt") : tr(L"Name", L"Name");
        icons_.draw(dc, Icon::Sort, rc.left + 16 * s, cy, 15 * s, color(cText, 0.9f));
        ComPtr<IDWriteTextLayout> text;
        if (SUCCEEDED(dw_->CreateTextLayout(t, UINT32(wcslen(t)), fInfo_.Get(), 96 * s, bh, &text))) {
            text->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            dc->DrawTextLayout({rc.left + 30 * s, y}, text.Get(), color(cText, 0.9f));
        }
        right = rc.left - 10 * s;
    }
    const float pitch = 24 * s;
    bool room = l.w > 700 * s;
    float x = right - (room ? pitch * float(dots_.size()) : 0);
    right = x - 14 * s;
    for (size_t i = 0; i < HueCount; ++i, x += pitch) {
        dotRc_[i] = {};
        if (!room || i >= dots_.size()) continue;
        dotRc_[i] = {x, y, x + pitch, y + bh};
        D2D1_POINT_2F c{x + pitch / 2, cy};
        bool on = dots_[i] == hue_, hot = hot_ == DotBtn + int(i);
        float r = (hot || on ? 7.5f : 6.5f) * s;
        dc->FillEllipse({c, r, r}, color(kDots[dots_[i]], hue_ < 0 || on || hot ? 1.0f : 0.4f));
        if (on) dc->DrawEllipse({c, 10 * s, 10 * s}, color(cText), 1.5f * s);
    }

    // Tabs. If they do not fit, the chosen one is moved into view together with a piece of its neighbors.
    const float left = float(l.pad), avail = right - left;
    float total = 0, a = 0, b = 0;
    for (auto& t : tabs_) {
        if (!t.text) {
            std::wstring name = t.name.empty() ? tr(L"All", L"Alle") : t.name;
            if (FAILED(dw_->CreateTextLayout(name.c_str(), UINT32(name.size()), fInfo_.Get(), 160 * s, bh, &t.text))) return;
            t.text->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            DWRITE_TEXT_METRICS m{};
            t.text->GetMetrics(&m);
            t.w = std::min(std::ceil(m.width), 160 * s) + 24 * s;
        }
        if (t.name == tab_) { a = total; b = total + t.w; }
        total += t.w + 4 * s;
    }
    tabX_ = std::min(tabX_, a - 30 * s);
    tabX_ = std::max(tabX_, b + 30 * s - avail);
    tabX_ = std::round(std::clamp(tabX_, 0.0f, std::max(0.0f, total - 4 * s - avail)));
    dc->PushAxisAlignedClip({left, y, std::max(left, right), y + bh}, D2D1_ANTIALIAS_MODE_ALIASED);
    float tx = left - tabX_;
    for (size_t i = 0; i < tabs_.size(); ++i) {
        auto& t = tabs_[i];
        D2D1_RECT_F rc{tx, y, tx + t.w, y + bh};
        tx += t.w + 4 * s;
        t.rc = {std::max(rc.left, left), y, std::min(rc.right, right), y + bh};
        if (t.rc.left >= t.rc.right) { t.rc = {}; continue; }
        bool on = t.name == tab_, hot = hot_ == TabBtn + int(i);
        if (on || hot) dc->FillRoundedRectangle({rc, 6 * s, 6 * s}, color(on ? cSel : cTile));
        dc->DrawTextLayout({rc.left + 12 * s, y}, t.text.Get(), color(on || hot ? cText : cDim));
    }
    dc->PopAxisAlignedClip();
}

// Name and shortcut of the button under the mouse.
void Picker::drawTip(ID2D1DeviceContext* dc) {
    const auto& l = lay_;
    const wchar_t* text = nullptr;
    std::wstring own;
    D2D1_RECT_F at{};
    if (hot_ >= TabBtn) {
        at = tabs_[size_t(hot_ - TabBtn)].rc;
        text = tr(L"Next folder   Tab", L"Nächster Ordner   Tab");
    } else if (hot_ >= DotBtn) {
        size_t i = size_t(hot_ - DotBtn);
        if (i >= dots_.size()) return;
        at = dotRc_[i];
        static const wchar_t* const names[HueCount] = {tr(L"Red", L"Rot"), tr(L"Orange", L"Orange"), tr(L"Yellow", L"Gelb"), tr(L"Green", L"Grün"),
                                                       tr(L"Blue", L"Blau"), tr(L"Purple", L"Lila"), tr(L"Pink", L"Rosa"), tr(L"Little color", L"Wenig Farbe")};
        own = (dots_[i] == hue_ ? tr(L"All colors", L"Alle Farben") : names[dots_[i]]) + std::wstring(tr(L"   Ctrl+", L"   Strg+")) + std::to_wstring(i + 1);
        text = own.c_str();
    } else if (hot_ >= CellBtn) {
        return;
    } else if (hot_) {
        at = btn_[hot_];
        if (hot_ == UpdateBtn) {
            own = L"Wallblink " + update_ + tr(L" is ready   Ctrl+U", L" ist bereit   Strg+U");
            text = own.c_str();
        }
        if (hot_ == GearBtn) text = tr(L"Settings   Ctrl+comma", L"Einstellungen   Strg+Komma");
        if (hot_ == SortBtn) text = tr(L"Change order   Ctrl+S", L"Reihenfolge ändern   Strg+S");
        if (hot_ == SizeBtn) text = tr(L"Picture size   Ctrl+mouse wheel", L"Bildgröße   Strg+Mausrad");
        if (hot_ == FolderBtn) text = tr(L"Choose folder   Ctrl+O", L"Ordner wählen   Strg+O");
        if (hot_ == NamesBtn && names_) text = tr(L"Hide file names   Ctrl+N", L"Dateinamen ausblenden   Strg+N");
        if (hot_ == NamesBtn && !names_) text = tr(L"Show file names   Ctrl+N", L"Dateinamen anzeigen   Strg+N");
        if (hot_ == RandomBtn) text = tr(L"Random picture   Ctrl+R", L"Zufälliges Bild   Strg+R");
        if (hot_ == UndoBtn) text = tr(L"Previous wallpaper   Ctrl+Z", L"Vorheriges Hintergrundbild   Strg+Z");
    } else if (part_ && hover_ >= 0 && hover_ < int(view_.size())) {
        auto p = tilePos(hover_);
        float x = p.x + (part_ == StarPart ? 19 : 48) * l.s, y = l.headH + l.pad / 2 + p.y - std::round(scroll_) + 19 * l.s;
        at = {x - 12 * l.s, y - 12 * l.s, x + 12 * l.s, y + 12 * l.s};
        if (part_ == EyePart) text = tr(L"Preview   hold Space", L"Vorschau   Leertaste halten");
        else if (view_[hover_]->fav) text = tr(L"Remove from favorites   Ctrl+F", L"Aus Favoriten entfernen   Strg+F");
        else text = tr(L"Add to favorites   Ctrl+F", L"Zu Favoriten hinzufügen   Strg+F");
    }
    ComPtr<IDWriteTextLayout> t;
    if (!text || FAILED(dw_->CreateTextLayout(text, UINT32(wcslen(text)), fLabel_.Get(), float(l.w), 26 * l.s, &t))) return;
    DWRITE_TEXT_METRICS m{};
    t->GetMetrics(&m);
    float w = std::ceil(m.width) + 20 * l.s, h = 26 * l.s;
    float x = std::round(std::clamp((at.left + at.right - w) / 2, 6 * l.s, std::max(6 * l.s, l.w - w - 6 * l.s))), y = std::round(at.bottom + 7 * l.s);
    if (y + h > l.h) y = at.top - 7 * l.s - h;
    t->SetMaxWidth(w);
    float a = easeOut(tipA_);
    y -= std::round(4 * l.s * (1 - a));   // fades in while moving down a little
    brush_->SetColor(rgb(cText, a));
    dc->FillRoundedRectangle({{x, y, x + w, y + h}, 6 * l.s, 6 * l.s}, brush_.Get());
    brush_->SetColor(rgb(cBg, a));
    dc->DrawTextLayout({x, y}, t.Get(), brush_.Get());
}
