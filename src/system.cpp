#include "system.h"
#include <algorithm>
#include <fstream>
#include <iterator>
#include <shellapi.h>
#include <shlwapi.h>
#include <shobjidl.h>

static constexpr int kMaxDepth = 8;
static constexpr size_t kMaxPictures = 20000;   // in case someone chooses a whole drive

static void scanInto(std::vector<FileEntry>& out, const std::wstring& folder, const std::wstring& tab, int depth, const std::wstring& skip,
                     const std::function<bool()>& cancel) {
    if (cancel()) return;
    std::vector<std::wstring> subs;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr,
                                FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            // Links could lead in circles.
            constexpr DWORD no = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_REPARSE_POINT;
            if (!(fd.dwFileAttributes & no) && wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) subs.push_back(fd.cFileName);
            continue;
        }
        const wchar_t* ext = PathFindExtensionW(fd.cFileName);
        static const wchar_t* const exts[] = {L".jpg", L".jpeg", L".png", L".bmp", L".webp"};
        if (std::none_of(std::begin(exts), std::end(exts), [&](auto e) { return !_wcsicmp(e, ext); })) continue;
        FileEntry e;
        e.name = fd.cFileName;
        e.path = folder + L"\\" + e.name;
        e.key = fnv1a(e.path.data(), e.path.size() * sizeof(wchar_t));
        e.key = fnv1a(&fd.ftLastWriteTime, sizeof fd.ftLastWriteTime, e.key);
        e.key = fnv1a(&fd.nFileSizeLow, sizeof fd.nFileSizeLow, e.key);
        e.tab = tab;
        auto ticks = [](const FILETIME& t) { return uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime; };
        e.added = std::max(ticks(fd.ftCreationTime), ticks(fd.ftLastWriteTime));
        out.push_back(std::move(e));
    } while (out.size() < kMaxPictures && FindNextFileW(h, &fd));
    FindClose(h);
    if (depth >= kMaxDepth) return;
    for (auto& s : subs) {
        std::wstring path = folder + L"\\" + s;
        if (out.size() < kMaxPictures && _wcsicmp(path.c_str(), skip.c_str())) scanInto(out, path, depth ? tab : s, depth + 1, skip, cancel);
    }
}

std::vector<FileEntry> scanFolder(const std::wstring& folder, const std::wstring& skip, const std::function<bool()>& cancel) {
    std::vector<FileEntry> out;
    scanInto(out, folder, L"", 0, skip, cancel);
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) {
        int c = StrCmpLogicalW(a.name.c_str(), b.name.c_str());
        return c ? c < 0 : a.name != b.name ? a.name < b.name : a.path < b.path;
    });
    return out;
}

HRESULT setWallpaper(const std::wstring& path) {
    // Select "Fill"; SystemParametersInfo reads the mode from here.
    const wchar_t* key = L"Control Panel\\Desktop";
    auto put = [&](const wchar_t* name, const wchar_t* value) {
        wchar_t cur[16] = L"";
        DWORD n = sizeof cur;
        if (RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_SZ, nullptr, cur, &n) != ERROR_SUCCESS || wcscmp(cur, value))
            RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_SZ, value, DWORD((wcslen(value) + 1) * sizeof(wchar_t)));
    };
    put(L"WallpaperStyle", L"10");
    put(L"TileWallpaper", L"0");
    // Direct way: visible after about 80 ms. IDesktopWallpaper takes 550-800 ms (Explorer converts and fades).
    if (SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, const_cast<wchar_t*>(path.c_str()), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE))
        return S_OK;

    ComPtr<IDesktopWallpaper> dw;
    HRESULT hr = CoCreateInstance(__uuidof(DesktopWallpaper), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dw));
    if (FAILED(hr)) return hr;
    dw->SetPosition(DWPOS_FILL);
    return dw->SetWallpaper(nullptr, path.c_str());
}

bool fullScreenAppRunning() {
    QUERY_USER_NOTIFICATION_STATE st;
    if (SUCCEEDED(SHQueryUserNotificationState(&st)) && (st == QUNS_BUSY || st == QUNS_RUNNING_D3D_FULL_SCREEN || st == QUNS_PRESENTATION_MODE))
        return true;
    // Borderless games: a window without title bar that covers the whole monitor
    HWND f = GetForegroundWindow();
    wchar_t cls[64] = L"";
    if (!f || !GetClassNameW(f, cls, 64) || !wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW")) return false;
    RECT r{};
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    if ((GetWindowLongW(f, GWL_STYLE) & WS_CAPTION) == WS_CAPTION || !GetWindowRect(f, &r) ||
        !GetMonitorInfoW(MonitorFromWindow(f, MONITOR_DEFAULTTONEAREST), &mi))
        return false;
    const RECT& m = mi.rcMonitor;
    return r.left <= m.left && r.top <= m.top && r.right >= m.right && r.bottom >= m.bottom;
}

std::vector<std::wstring> readLines(const std::wstring& file) {
    std::ifstream in(file.c_str(), std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(in)), {});
    std::vector<std::wstring> out;
    for (size_t p = 0; p < s.size();) {
        size_t e = std::min(s.find_first_of("\r\n", p), s.size());
        int n = MultiByteToWideChar(CP_UTF8, 0, s.data() + p, int(e - p), nullptr, 0);
        std::wstring w(size_t(n), 0);
        MultiByteToWideChar(CP_UTF8, 0, s.data() + p, int(e - p), w.data(), n);
        if (!w.empty()) out.push_back(std::move(w));
        p = e + 1;
    }
    return out;
}

bool writeLines(const std::wstring& file, const std::vector<std::wstring>& lines) {
    std::wstring tmp = file + L".tmp";
    {
        std::ofstream o(tmp.c_str(), std::ios::binary | std::ios::trunc);
        for (auto& l : lines) {
            int n = WideCharToMultiByte(CP_UTF8, 0, l.data(), int(l.size()), nullptr, 0, nullptr, nullptr);
            std::string s(size_t(n), 0);
            WideCharToMultiByte(CP_UTF8, 0, l.data(), int(l.size()), s.data(), n, nullptr, nullptr);
            o << s << "\r\n";
        }
        o.close();
        if (!o) { DeleteFileW(tmp.c_str()); return false; }
    }
    return MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

void ActionThread::start() {
    t_ = std::thread([this] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        for (;;) {
            std::function<void()> f;
            {
                std::unique_lock l(m_);
                cv_.wait(l, [&] { return stop_ || !q_.empty(); });
                if (q_.empty()) break;   // finish everything before stopping
                f = std::move(q_.front());
                q_.pop_front();
            }
            f();
        }
        CoUninitialize();
    });
}

void ActionThread::stop() {
    { std::lock_guard l(m_); stop_ = true; }
    cv_.notify_all();
    if (t_.joinable()) t_.join();
}

void ActionThread::post(std::function<void()> f) {
    { std::lock_guard l(m_); q_.push_back(std::move(f)); }
    cv_.notify_all();
}
