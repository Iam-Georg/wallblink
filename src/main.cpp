// Wallblink - a very fast wallpaper picker.
//   --log            writes measurements to <data dir>\log.txt
//   --data <dir>     different data directory (default: %LOCALAPPDATA%\Wallblink)
//   --choose-folder  folder dialog (separate process, keeps the background process small)
//   --quit           quits the running instance
//   --check-update   looks for a new version (separate process, see update.h)
//   --updated <pid>  started by the previous version after an update
//   --dry-run        for tests: changes neither the wallpaper nor the autostart entry, only logs it
#include "config.h"
#include "picker.h"
#include "starter.h"
#include "tray.h"
#include "update.h"
#include <cstdarg>
#include <cstdio>
#include <shellapi.h>
#include <shlobj.h>

bool g_logOn = false;
static std::wstring g_logPath;

void logf(const char* fmt, ...) {
    if (!g_logOn) return;
    static std::mutex m;
    std::lock_guard l(m);
    FILE* f = _wfopen(g_logPath.c_str(), L"a");
    if (!f) return;
    fprintf(f, "%12.2f  ", nowMs());
    va_list a;
    va_start(a, fmt);
    vfprintf(f, fmt, a);
    va_end(a);
    fputc('\n', f);
    fclose(f);
}

static constexpr UINT WM_FILES = WM_APP + 10, WM_CONFIG = WM_APP + 11, WM_OPEN = WM_APP + 12, WM_NAMES = WM_APP + 13,
                      WM_UPDATE = WM_APP + 14, WM_UPDATE_FAILED = WM_APP + 15;

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
    std::wstring dataDir, restartArgs;
    bool quit = false, choose = false, dry = false, check = false;
    DWORD updatedFrom = 0;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--log") { g_logOn = true; restartArgs += L" --log"; }
        else if (a == L"--check-update") check = true;
        else if (a == L"--updated" && i + 1 < argc) updatedFrom = wcstoul(argv[++i], nullptr, 10);
        else if (a == L"--quit") quit = true;
        else if (a == L"--dry-run") dry = true;
        else if (a == L"--choose-folder") choose = true;
        else if (a == L"--data" && i + 1 < argc) { dataDir = argv[++i]; restartArgs += L" --data \"" + dataDir + L"\""; }
    }
    LocalFree(argv);

    PWSTR p = nullptr;
    if (dataDir.empty() && SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p)))
        dataDir = std::wstring(p) + L"\\Wallblink";
    CoTaskMemFree(p);
    std::wstring cacheDir = dataDir + L"\\thumbs", screenDir = dataDir + L"\\screen", configFile = dataDir + L"\\config.ini";
    SHCreateDirectoryExW(nullptr, cacheDir.c_str(), nullptr);
    CreateDirectoryW(screenDir.c_str(), nullptr);
    g_logPath = dataDir + L"\\log.txt";

    if (choose) {
        CreateMutexW(nullptr, FALSE, L"Local\\WallblinkChooseFolder");
        if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;   // dialog is already open
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (chooseFolder(configFile))
            if (HWND h = FindWindowW(L"WallblinkWindow", nullptr)) {
                DWORD pid = 0;
                GetWindowThreadProcessId(h, &pid);
                AllowSetForegroundWindow(pid);
                PostMessageW(h, WM_OPEN, 0, 0);   // show the new pictures right away
            }
        return 0;
    }

    if (check) { runUpdateCheck(dataDir, WM_UPDATE); return 0; }
    if (updatedFrom) finishUpdate(dataDir, updatedFrom);

    // Single instance: a second start opens the existing window.
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\WallblinkSingleInstance");
    bool running = GetLastError() == ERROR_ALREADY_EXISTS;
    if (running || quit) {
        if (HWND h = FindWindowW(L"WallblinkWindow", nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(h, quit ? WM_CLOSE : WM_OPEN, 0, 0);
        }
        CloseHandle(mutex);
        return 0;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Config cfg = loadConfig(configFile);
    ActionThread actions;
    Picker picker;
    Tray tray;
    Watcher watcher;

    picker.dataDir = dataDir;
    picker.onSave = [&](const std::wstring& file, std::vector<std::wstring> lines) {
        actions.post([file, lines = std::move(lines)] {
            if (!writeLines(file, lines)) logf("could not write %ls", file.c_str());
        });
    };
    std::atomic<bool> names{cfg.names};   // also read by the tray thread
    std::atomic<Motion> motion{cfg.motion};
    picker.motion = [&] { return motionActive(motion); };
    picker.setConfig(cfg);
    // While own changes are still being written, the file is out of date. Writing it triggers another WM_CONFIG.
    std::atomic<int> writing{0};
    auto save = [&](std::function<void()> f) {
        ++writing;
        actions.post([&writing, f = std::move(f)] { f(); --writing; });
    };
    picker.onNames = [&](bool show) {
        names = show;
        save([configFile, show] { writeNames(configFile, show); });
    };
    picker.onSort = [&](Sort s) { save([configFile, s] { writeSort(configFile, s); }); };
    picker.onColumns = [&](int n) { save([configFile, n] { writeColumns(configFile, n); }); };
    picker.onSetting = [&](std::wstring key, std::wstring value) { save([configFile, key, value] { writeValue(configFile, key, value); }); };
    picker.onAutostart = [&, dry](bool on) {
        actions.post([dry, on] {
            logf("autostart %d%s", on, dry ? " (dry run)" : "");
            if (!dry) setAutostart(on);
        });
    };
    picker.canUpdate = updatesSupported();
    picker.onUpdate = [&, dry] {
        actions.post([dry, dataDir, restartArgs, &picker] {
            bool ok = !dry && installUpdate(dataDir, restartArgs);
            PostMessageW(picker.hwnd(), ok ? WM_CLOSE : WM_UPDATE_FAILED, 0, 0);
        });
    };
    auto checkForUpdate = [&, dry] {
        if (cfg.updates && !dry && updatesSupported()) actions.post([dataDir] { startUpdateCheck(dataDir); });
    };
    if (!picker.create(inst, cacheDir, screenDir, cfg.gpu)) return 1;
    HWND hwnd = picker.hwnd();
    actions.start();

    std::wstring folder = cfg.folder;
    bool starter = cfg.starter;
    std::mutex folderMutex;   // folder and starter are also read by the tray thread

    // Built-in pictures are drawn when they are needed for the first time.
    std::atomic<bool> starterStop{false};
    std::thread starterThread;
    picker.starterDir = dataDir + L"\\starter";
    auto ensureStarter = [&] {
        if (!cfg.starter || starterThread.joinable()) return;
        starterThread = std::thread([&starterStop, dir = picker.starterDir] {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            createStarterPictures(dir, starterStop);
            CoUninitialize();
            HeapCompact(GetProcessHeap(), 0);
        });
    };
    ensureStarter();
    tray.onOpen = [&] { PostMessageW(hwnd, WM_OPEN, 0, 0); };
    tray.onQuit = [&] { PostMessageW(hwnd, WM_CLOSE, 0, 0); };
    tray.onFolder = [&] {
        std::lock_guard l(folderMutex);
        actions.post([f = folder] { ShellExecuteW(nullptr, L"explore", f.c_str(), nullptr, nullptr, SW_SHOWNORMAL); });
    };
    tray.onChooseFolder = [&] {
        actions.post([dataDir] {
            wchar_t exe[32768];
            GetModuleFileNameW(nullptr, exe, 32768);
            std::wstring args = L"--choose-folder --data \"" + dataDir + L"\"";
            ShellExecuteW(nullptr, L"open", exe, args.c_str(), nullptr, SW_SHOWNORMAL);
        });
    };
    picker.onChooseFolder = tray.onChooseFolder;
    tray.onStarter = [&] {
        actions.post([configFile, hwnd] {
            if (writeFolder(configFile, L"")) PostMessageW(hwnd, WM_OPEN, 0, 0);
        });
    };
    tray.onNames = [&] { PostMessageW(hwnd, WM_NAMES, 0, 0); };
    tray.onMotion = [&] {
        bool on = !motionActive(motion);
        motion = on ? Motion::On : Motion::Off;
        actions.post([configFile, on] { writeMotion(configFile, on); });
    };
    tray.motionShown = [&] { return motionActive(motion); };
    tray.namesShown = [&] { return names.load(); };
    tray.starterActive = [&] {
        std::lock_guard l(folderMutex);
        return starter;
    };
    tray.start(inst);

    auto registerHotkey = [&] {
        UnregisterHotKey(hwnd, 1);
        bool ok = RegisterHotKey(hwnd, 1, cfg.mods | MOD_NOREPEAT, cfg.vk);
        logf("hotkey %ls valid=%d registered=%d", cfg.hotkeyText.c_str(), cfg.hotkeyValid, ok);
        if (!cfg.hotkeyValid)
            tray.notify(L"Hotkey \"" + cfg.hotkeyText +
                        tr(L"\" in config.ini is not valid. Using Win+Y.", L"\" in config.ini ist ungültig. Es gilt Win+Y."));
        std::wstring active = cfg.hotkeyValid ? cfg.hotkeyText : L"Win+Y";
        if (!ok) {   // taken -> fall back, so the window always stays reachable
            bool alt = RegisterHotKey(hwnd, 1, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'W');
            tray.notify(L"Hotkey " + active + tr(L" is already taken. ", L" ist schon belegt. ") +
                        (alt ? tr(L"Using Ctrl+Alt+W for now.", L"Es gilt vorerst Strg+Alt+W.")
                             : tr(L"Please change it in config.ini.", L"Bitte in config.ini ändern.")));
            active = alt ? tr(L"Ctrl+Alt+W", L"Strg+Alt+W") : tr(L"no hotkey", L"kein Hotkey");
        }
        tray.setTip(active);
    };
    registerHotkey();

    picker.onPick = [&, dry](const std::wstring& path) {
        actions.post([path, dry, &tray] {
            if (dry) { logf("setWallpaper (dry run) %ls", path.c_str()); return; }
            double t = nowMs();
            HRESULT hr = setWallpaper(path);
            logf("setWallpaper hr=0x%08lx %.1f ms", static_cast<unsigned long>(hr), nowMs() - t);
            if (FAILED(hr)) tray.notify(tr(L"The picture could not be set as wallpaper.", L"Das Bild konnte nicht als Hintergrund gesetzt werden."));
        });
    };
    picker.onMessage = [&](UINT m, WPARAM w) {
        if (m == WM_OPEN) {
            picker.show(nowMs());
        } else if (m == WM_UPDATE) {
            if (w > ownVersion()) picker.setUpdate(versionText(uint32_t(w)));
        } else if (m == WM_UPDATE_FAILED) {
            picker.setUpdate(L"");
            picker.setStatus(tr(L"The update did not work.", L"Update hat nicht geklappt."));
        } else if (m == WM_NAMES) {
            picker.toggleNames();
        } else if (m == WM_FILES) {
            std::wstring f;
            auto files = watcher.takeFiles(f);
            picker.setFiles(std::move(files), f);
        } else if (m == WM_CONFIG && !writing) {
            Config n = loadConfig(configFile);
            bool hk = n.hotkeyText != cfg.hotkeyText, dir = n.folder != cfg.folder, gpu = n.gpu != cfg.gpu;
            bool look = n.updates && !cfg.updates;
            cfg = n;
            names = cfg.names;
            motion = cfg.motion;
            picker.setConfig(cfg);
            if (look) checkForUpdate();
            if (hk) registerHotkey();
            if (gpu) picker.setHardware(cfg.gpu);
            if (dir) {
                { std::lock_guard l(folderMutex); folder = cfg.folder; starter = cfg.starter; }
                ensureStarter();
                watcher.setFolder(cfg.folder);
            }
        }
    };
    watcher.start(hwnd, WM_FILES, WM_CONFIG, dataDir, cfg.folder);
    actions.post(refreshAutostart);
    checkForUpdate();
    if (updatedFrom) PostMessageW(hwnd, WM_OPEN, 0, 0);

    int rc = picker.run();
    starterStop = true;
    if (starterThread.joinable()) starterThread.join();
    UnregisterHotKey(hwnd, 1);
    watcher.stop();
    actions.stop();
    tray.stop();
    picker.destroy();
    return rc;
}
