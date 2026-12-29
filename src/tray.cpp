#include "tray.h"
#include "config.h"
#include <memory>

namespace {
constexpr UINT WM_ICON = WM_APP + 1, WM_TIP = WM_APP + 2, WM_INFO = WM_APP + 3;
enum Cmd { Open = 1, Folder, Choose, Starter, Names, Motion, Autostart, Quit };
}

void Tray::start(HINSTANCE inst) {
    inst_ = inst;
    std::promise<void> ready;
    auto f = ready.get_future();
    t_ = std::thread([this, &ready] {
        WNDCLASSW wc{};
        wc.lpfnWndProc = wndProc;
        wc.hInstance = inst_;
        wc.lpszClassName = L"WallblinkTray";
        RegisterClassW(&wc);
        taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
        // Not HWND_MESSAGE: only normal windows receive "TaskbarCreated".
        hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst_, this);
        icon_ = HICON(LoadImageW(inst_, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                 GetSystemMetrics(SM_CYSMICON), 0));
        ready.set_value();
        add();
        MSG m;
        while (GetMessageW(&m, nullptr, 0, 0) > 0) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        DestroyIcon(icon_);
    });
    f.wait();
}

void Tray::stop() {
    if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
    if (t_.joinable()) t_.join();
}

void Tray::setTip(const std::wstring& hotkey) {
    PostMessageW(hwnd_, WM_TIP, 0, LPARAM(new std::wstring(L"Wallblink \x2013 " + hotkey)));
}

void Tray::notify(const std::wstring& text) { PostMessageW(hwnd_, WM_INFO, 0, LPARAM(new std::wstring(text))); }

LRESULT CALLBACK Tray::wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE)
        SetWindowLongPtrW(h, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto* p = reinterpret_cast<Tray*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    return p && p->hwnd_ ? p->handle(m, w, l) : DefWindowProcW(h, m, w, l);
}

static NOTIFYICONDATAW base(HWND h) {
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof n;
    n.hWnd = h;
    n.uID = 1;
    return n;
}

void Tray::add() {
    auto n = base(hwnd_);
    n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    n.hIcon = icon_;
    n.uCallbackMessage = WM_ICON;
    lstrcpynW(n.szTip, tip_.c_str(), ARRAYSIZE(n.szTip));
    // Right after sign-in the taskbar may not be ready yet.
    if (Shell_NotifyIconW(NIM_ADD, &n) || Shell_NotifyIconW(NIM_MODIFY, &n)) KillTimer(hwnd_, 1);
    else SetTimer(hwnd_, 1, 3000, nullptr);
}

void Tray::menu() {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, Open, tr(L"Open", L"Öffnen"));
    AppendMenuW(m, MF_STRING, Folder, tr(L"Show folder", L"Ordner öffnen"));
    AppendMenuW(m, MF_STRING, Choose, tr(L"Choose folder\x2026", L"Ordner wählen\x2026"));
    AppendMenuW(m, MF_STRING | (starterActive() ? MF_CHECKED : 0), Starter, tr(L"Use starter pictures", L"Startbilder verwenden"));
    AppendMenuW(m, MF_STRING | (namesShown() ? MF_CHECKED : 0), Names, tr(L"Show file names", L"Dateinamen anzeigen"));
    AppendMenuW(m, MF_STRING | (motionShown() ? MF_CHECKED : 0), Cmd::Motion, tr(L"Animations", L"Animationen"));
    AppendMenuW(m, MF_STRING | (autostartEnabled() ? MF_CHECKED : 0), Autostart, tr(L"Start with Windows", L"Mit Windows starten"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, Quit, tr(L"Quit", L"Beenden"));
    SetMenuDefaultItem(m, Open, FALSE);
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(hwnd_);   // otherwise the menu does not close on a click outside
    int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (c == Open) onOpen();
    if (c == Folder) onFolder();
    if (c == Choose) onChooseFolder();
    if (c == Starter) onStarter();
    if (c == Names) onNames();
    if (c == Cmd::Motion) onMotion();
    if (c == Autostart) setAutostart(!autostartEnabled());
    if (c == Quit) onQuit();
}

LRESULT Tray::handle(UINT m, WPARAM w, LPARAM l) {
    if (m == taskbarCreated_) { add(); return 0; }
    switch (m) {
        case WM_ICON:
            if (l == WM_LBUTTONUP) onOpen();
            if (l == WM_RBUTTONUP) menu();
            return 0;
        case WM_TIP: {
            std::unique_ptr<std::wstring> s(reinterpret_cast<std::wstring*>(l));
            tip_ = *s;
            auto n = base(hwnd_);
            n.uFlags = NIF_TIP;
            lstrcpynW(n.szTip, tip_.c_str(), ARRAYSIZE(n.szTip));
            Shell_NotifyIconW(NIM_MODIFY, &n);
            return 0;
        }
        case WM_INFO: {
            std::unique_ptr<std::wstring> s(reinterpret_cast<std::wstring*>(l));
            auto n = base(hwnd_);
            n.uFlags = NIF_INFO;
            n.dwInfoFlags = NIIF_WARNING | NIIF_RESPECT_QUIET_TIME;
            lstrcpynW(n.szInfoTitle, L"Wallblink", ARRAYSIZE(n.szInfoTitle));
            lstrcpynW(n.szInfo, s->c_str(), ARRAYSIZE(n.szInfo));
            Shell_NotifyIconW(NIM_MODIFY, &n);
            return 0;
        }
        case WM_TIMER: add(); return 0;
        case WM_CLOSE: {
            auto n = base(hwnd_);
            Shell_NotifyIconW(NIM_DELETE, &n);
            DestroyWindow(hwnd_);
            return 0;
        }
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd_, m, w, l);
}
