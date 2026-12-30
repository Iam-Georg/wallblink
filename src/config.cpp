#include "config.h"
#include <algorithm>
#include <fstream>
#include <iterator>
#include <shlobj.h>
#include <shobjidl.h>

namespace {

const char kDefault[] =
    "# Wallblink - changes apply as soon as you save this file. Most of it is also in the settings of the window.\r\n"
    "\r\n"
    "# Hotkey: Ctrl, Alt, Shift, Win + letter, digit, F1-F24 or Space\r\n"
    "hotkey = Win+Y\r\n"
    "\r\n"
    "# Folder with your pictures. Empty = built-in starter pictures\r\n"
    "folder =\r\n"
    "\r\n"
    "# File names below the pictures: show or hide (Ctrl+N switches)\r\n"
    "names = show\r\n"
    "\r\n"
    "# Order after the favorites: name, newest or used (Ctrl+S switches)\r\n"
    "sort = name\r\n"
    "\r\n"
    "# Pictures per row, 3 (large) to 6 (small) (Ctrl+mouse wheel changes it)\r\n"
    "columns = 4\r\n"
    "\r\n"
    "# Automatic change: off, start (each time Wallblink starts), daily or daynight\r\n"
    "change = off\r\n"
    "# Pictures for start and daily: all or favorites\r\n"
    "change_from = all\r\n"
    "# Pictures and times for daynight\r\n"
    "day_picture =\r\n"
    "night_picture =\r\n"
    "day_start = 07:00\r\n"
    "night_start = 19:00\r\n"
    "\r\n"
    "# Look for a new version on GitHub at the start: on or off\r\n"
    "updates = on\r\n"
    "\r\n"
    "# Highlight and light around the mouse: color (of the picture) or white\r\n"
    "light = color\r\n"
    "\r\n"
    "# Animations: on, off or system (as set in Windows)\r\n"
    "animations = system\r\n"
    "\r\n"
    "# software = little memory, leaves the graphics card alone. gpu = graphics card (about 50 MB more)\r\n"
    "renderer = software\r\n";

std::string narrow(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::wstring trim(std::wstring s) {
    auto a = s.find_first_not_of(L" \t\r\n\""), b = s.find_last_not_of(L" \t\r\n\"");
    return a == s.npos ? L"" : s.substr(a, b - a + 1);
}

std::wstring lower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), DWORD(s.size()));
    return s;
}

std::wstring expand(const std::wstring& s) {
    wchar_t b[2048];
    DWORD n = ExpandEnvironmentStringsW(s.c_str(), b, 2048);
    std::wstring r = n && n <= 2048 ? b : s;
    while (r.size() > 3 && (r.back() == L'\\' || r.back() == L'/')) r.pop_back();
    return r;
}

bool parseHotkey(const std::wstring& text, UINT& mods, UINT& vk) {
    mods = vk = 0;
    std::wstring t = lower(text);
    for (size_t p = 0; p <= t.size();) {
        size_t e = std::min(t.find(L'+', p), t.size());
        std::wstring k = trim(t.substr(p, e - p));
        p = e + 1;
        UINT v = 0;
        if (k == L"strg" || k == L"ctrl" || k == L"control") mods |= MOD_CONTROL;
        else if (k == L"alt") mods |= MOD_ALT;
        else if (k == L"umschalt" || k == L"shift") mods |= MOD_SHIFT;
        else if (k == L"win" || k == L"windows") mods |= MOD_WIN;
        else if (k == L"leertaste" || k == L"space") v = VK_SPACE;
        else if (k.size() == 1 && ((k[0] >= L'a' && k[0] <= L'z') || (k[0] >= L'0' && k[0] <= L'9'))) v = UINT(towupper(k[0]));
        else if (k.size() > 1 && k[0] == L'f' && _wtoi(&k[1]) >= 1 && _wtoi(&k[1]) <= 24) v = VK_F1 + UINT(_wtoi(&k[1])) - 1;
        else return false;
        if (v) {
            if (vk) return false;
            vk = v;
        }
    }
    // Without a modifier only F-keys are allowed, otherwise the key would be blocked everywhere.
    return vk && (mods || vk >= VK_F1);
}

int parseTime(const std::wstring& s, int def) {
    int h = 0, m = 0;
    return swscanf(s.c_str(), L"%d:%d", &h, &m) >= 1 && h >= 0 && h < 24 && m >= 0 && m < 60 ? h * 60 + m : def;
}

constexpr wchar_t kRun[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", kRunName[] = L"Wallblink";

std::wstring runCommand() {
    wchar_t b[32768];
    GetModuleFileNameW(nullptr, b, 32768);
    return L"\"" + std::wstring(b) + L"\"";
}

struct DirWatch {
    HANDLE dir = INVALID_HANDLE_VALUE;
    OVERLAPPED ov{};
    alignas(DWORD) BYTE buf[16384];

    DirWatch() { ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr); }
    ~DirWatch() { close(); CloseHandle(ov.hEvent); }
    bool active() const { return dir != INVALID_HANDLE_VALUE; }
    void close() {
        if (!active()) return;
        DWORD n;
        CancelIoEx(dir, &ov);
        GetOverlappedResult(dir, &ov, &n, TRUE);
        CloseHandle(dir);
        dir = INVALID_HANDLE_VALUE;
        ResetEvent(ov.hEvent);
    }
    bool subtree = false;
    bool open(const std::wstring& path, bool withSubfolders) {
        close();
        subtree = withSubfolders;
        dir = CreateFileW(path.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                          OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        return active() && arm();
    }
    bool arm() {
        HANDLE e = ov.hEvent;
        ov = {};
        ov.hEvent = e;
        ResetEvent(e);
        if (ReadDirectoryChangesW(dir, buf, sizeof buf, subtree,
                                  (subtree ? FILE_NOTIFY_CHANGE_DIR_NAME : 0) | FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE, nullptr,
                                  &ov, nullptr))
            return true;
        CloseHandle(dir);
        dir = INVALID_HANDLE_VALUE;
        return false;
    }
    // Evaluates the event. touched = matching file (or buffer overflow).
    void collect(const wchar_t* name, bool& touched) {
        DWORD n = 0;
        if (!GetOverlappedResult(dir, &ov, &n, FALSE)) {   // folder deleted or drive gone
            CloseHandle(dir);
            dir = INVALID_HANDLE_VALUE;
            ResetEvent(ov.hEvent);
            touched = true;
            return;
        }
        if (!n || !name) touched = true;
        for (DWORD off = 0; n && name;) {
            auto* i = reinterpret_cast<FILE_NOTIFY_INFORMATION*>(buf + off);
            if (!_wcsicmp(std::wstring(i->FileName, i->FileNameLength / 2).c_str(), name)) touched = true;
            if (!i->NextEntryOffset) break;
            off += i->NextEntryOffset;
        }
        arm();
    }
};

} // namespace

bool motionActive(Motion m) {
    BOOL effects = TRUE;
    if (m == Motion::System) SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &effects, 0);
    return m == Motion::On || (m == Motion::System && effects);
}

const wchar_t* changeName(Change c) {
    return c == Change::Start ? L"start" : c == Change::Daily ? L"daily" : c == Change::DayNight ? L"daynight" : L"off";
}

std::wstring timeText(int minutes) {
    wchar_t b[32];
    swprintf(b, 32, L"%02d:%02d", minutes / 60, minutes % 60);
    return b;
}

Config loadConfig(const std::wstring& file) {
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::ofstream o(file.c_str(), std::ios::binary);
        o << kDefault;
    }
    Config c;
    c.folder.clear();
    std::ifstream in(file.c_str(), std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(in)), {});
    if (s.starts_with("\xEF\xBB\xBF")) s.erase(0, 3);
    std::wstring t = widen(s);
    for (size_t p = 0; p < t.size();) {
        size_t e = std::min(t.find(L'\n', p), t.size());
        std::wstring line = trim(t.substr(p, e - p));
        p = e + 1;
        size_t q = line.find(L'=');
        if (line.empty() || line[0] == L'#' || line[0] == L';' || q == line.npos) continue;
        std::wstring k = lower(trim(line.substr(0, q))), v = trim(line.substr(q + 1));
        if (k == L"hotkey") c.hotkeyText = v;
        else if (k == L"folder" && !v.empty()) c.folder = v;
        else if (k == L"names") c.names = lower(v) != L"hide";
        else if (k == L"sort") c.sort = lower(v) == L"newest" ? Sort::Newest : lower(v) == L"used" ? Sort::Used : Sort::Name;
        else if (k == L"columns") { if (int n = _wtoi(v.c_str())) c.columns = std::clamp(n, kMinColumns, kMaxColumns); }
        else if (k == L"change") {
            for (Change x : {Change::Start, Change::Daily, Change::DayNight})
                if (lower(v) == changeName(x)) c.change = x;
        }
        else if (k == L"change_from") c.favoritesOnly = lower(v) == L"favorites";
        else if (k == L"day_picture") c.dayPicture = v;
        else if (k == L"night_picture") c.nightPicture = v;
        else if (k == L"day_start") c.dayStart = parseTime(v, c.dayStart);
        else if (k == L"night_start") c.nightStart = parseTime(v, c.nightStart);
        else if (k == L"updates") c.updates = lower(v) != L"off";
        else if (k == L"light") c.colorLight = lower(v) != L"white";
        else if (k == L"animations") c.motion = lower(v) == L"on" ? Motion::On : lower(v) == L"off" ? Motion::Off : Motion::System;
        else if (k == L"renderer") c.gpu = lower(v) == L"gpu";
    }
    if (c.nightStart == c.dayStart) c.nightStart = (c.dayStart + 12 * 60) % (24 * 60);
    c.starter = c.folder.empty();
    c.folder = c.starter ? file.substr(0, file.find_last_of(L'\\')) + L"\\starter" : expand(c.folder);
    c.hotkeyValid = parseHotkey(c.hotkeyText, c.mods, c.vk);
    if (!c.hotkeyValid) { c.mods = MOD_WIN; c.vk = 'Y'; }
    return c;
}

bool chooseFolder(const std::wstring& file) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return false;
    DWORD opt = 0;
    dlg->GetOptions(&opt);
    dlg->SetOptions(opt | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(tr(L"Choose your wallpaper folder", L"Ordner mit Wallpapern wählen"));
    ComPtr<IShellItem> cur, res;
    Config now = loadConfig(file);
    HRESULT hr = now.starter ? SHGetKnownFolderItem(FOLDERID_Pictures, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&cur))
                             : SHCreateItemFromParsingName(now.folder.c_str(), nullptr, IID_PPV_ARGS(&cur));
    if (SUCCEEDED(hr)) dlg->SetFolder(cur.Get());
    PWSTR p = nullptr;
    if (FAILED(dlg->Show(nullptr)) || FAILED(dlg->GetResult(&res)) || FAILED(res->GetDisplayName(SIGDN_FILESYSPATH, &p)))
        return false;
    std::wstring folder = p;
    CoTaskMemFree(p);
    return writeFolder(file, folder);
}

bool writeValue(const std::wstring& file, const std::wstring& key, const std::wstring& value) {
    std::string entry = narrow(value.empty() ? key + L" =" : key + L" = " + value);
    std::string s, out;
    {
        std::ifstream in(file.c_str(), std::ios::binary);
        s.assign(std::istreambuf_iterator<char>(in), {});
    }
    bool done = false;
    for (size_t a = 0; a < s.size();) {
        size_t e = std::min(s.find('\n', a), s.size());
        std::string line = s.substr(a, e - a);
        a = e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t q = line.find('=');
        if (q != line.npos && lower(trim(widen(line.substr(0, q)))) == key) {
            if (done) continue;
            line = entry;
            done = true;
        }
        out += line + "\r\n";
    }
    if (!done) out += entry + "\r\n";
    std::ofstream o(file.c_str(), std::ios::binary | std::ios::trunc);
    o << out;
    return bool(o);
}

bool writeFolder(const std::wstring& file, const std::wstring& folder) { return writeValue(file, L"folder", folder); }
bool writeMotion(const std::wstring& file, bool on) { return writeValue(file, L"animations", on ? L"on" : L"off"); }
bool writeNames(const std::wstring& file, bool show) { return writeValue(file, L"names", show ? L"show" : L"hide"); }

bool writeSort(const std::wstring& file, Sort sort) {
    return writeValue(file, L"sort", sort == Sort::Newest ? L"newest" : sort == Sort::Used ? L"used" : L"name");
}
bool writeColumns(const std::wstring& file, int columns) { return writeValue(file, L"columns", std::to_wstring(columns)); }

bool autostartEnabled() {
    return RegGetValueW(HKEY_CURRENT_USER, kRun, kRunName, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

void setAutostart(bool on) {
    if (on) {
        std::wstring c = runCommand();
        RegSetKeyValueW(HKEY_CURRENT_USER, kRun, kRunName, REG_SZ, c.c_str(), DWORD((c.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRun, kRunName);
    }
}

void refreshAutostart() {
    if (autostartEnabled()) setAutostart(true);
}

// ---------------------------------------------------------------- Watcher

void Watcher::start(HWND notify, UINT msgFiles, UINT msgConfig, std::wstring dataDir, std::wstring folder) {
    notify_ = notify;
    msgFiles_ = msgFiles;
    msgConfig_ = msgConfig;
    dataDir_ = std::move(dataDir);
    folder_ = std::move(folder);
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    t_ = std::thread([this] { run(); });
}

void Watcher::stop() {
    { std::lock_guard l(m_); stop_ = true; }
    if (wake_) SetEvent(wake_);
    if (t_.joinable()) t_.join();
    if (wake_) CloseHandle(wake_);
    wake_ = nullptr;
}

void Watcher::setFolder(std::wstring f) {
    { std::lock_guard l(m_); folder_ = std::move(f); }
    SetEvent(wake_);
}

std::vector<FileEntry> Watcher::takeFiles(std::wstring& folder) {
    std::lock_guard l(m_);
    folder = filesFolder_;
    return std::move(files_);
}

void Watcher::run() {
    auto pics = std::make_unique<DirWatch>(), cfg = std::make_unique<DirWatch>();
    cfg->open(dataDir_, false);
    std::wstring folder;
    double firstChange = 0;       // 0 = nothing pending
    bool cfgChanged = false, scanNow = true;
    for (;;) {
        {
            std::lock_guard l(m_);
            if (stop_) return;
            if (folder != folder_) {
                folder = folder_;
                pics->close();
                scanNow = true;
            }
        }
        if (!pics->active() && pics->open(folder, true)) scanNow = true;   // folder is (back) there
        if (scanNow) {
            scanNow = false;
            firstChange = 0;
            double t = nowMs();
            auto f = scanFolder(folder, dataDir_, [&] {
                std::lock_guard l(m_);
                return stop_ || folder != folder_;
            });
            logf("scan: %zu files, %.2f ms", f.size(), nowMs() - t);
            {
                std::lock_guard l(m_);
                if (stop_ || folder != folder_) continue;   // incomplete, start over
                files_ = std::move(f);
                filesFolder_ = folder;
            }
            PostMessageW(notify_, msgFiles_, 0, 0);
        }

        HANDLE h[] = {wake_, pics->ov.hEvent, cfg->ov.hEvent};
        // Collect changes briefly; without a folder look every 2 s; otherwise sleep indefinitely.
        DWORD timeout = firstChange || cfgChanged ? 120 : pics->active() ? INFINITE : 2000;
        DWORD r = WaitForMultipleObjects(3, h, FALSE, timeout);
        bool pic = false, conf = false;
        if (r == WAIT_OBJECT_0 + 1) pics->collect(nullptr, pic);
        if (r == WAIT_OBJECT_0 + 2) cfg->collect(L"config.ini", conf);
        if (pic && !firstChange) firstChange = nowMs();
        if (conf) cfgChanged = true;
        if (r == WAIT_TIMEOUT && cfgChanged) {
            cfgChanged = false;
            PostMessageW(notify_, msgConfig_, 0, 0);
        }
        // Keep updating during long-running activity (large copy jobs).
        if (firstChange && (r == WAIT_TIMEOUT || nowMs() - firstChange > 1000)) scanNow = true;
    }
}
