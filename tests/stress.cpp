// Stress test for a running instance started with its own --data directory.
//   stress <seconds> <picture dir> <source image dir> <config.ini> [seed]
// The instance must run with --dry-run, because this also picks pictures and changes settings.
// Posts window messages directly, so it never types into other windows.
// Meanwhile a second thread adds, truncates, corrupts, renames and deletes files and rewrites the config.
#include "../src/util.h"
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <psapi.h>
#include <random>
#include <thread>
namespace fs = std::filesystem;

static HWND wnd() { return FindWindowW(L"WallblinkWindow", nullptr); }

struct Usage { double mb; DWORD handles, gdi, user; };
static Usage usage(HANDLE p) {
    PROCESS_MEMORY_COUNTERS_EX m{};
    GetProcessMemoryInfo(p, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m);
    DWORD h = 0;
    GetProcessHandleCount(p, &h);
    return {m.PrivateUsage / 1048576.0, h, GetGuiResources(p, GR_GDIOBJECTS), GetGuiResources(p, GR_USEROBJECTS)};
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 5 || !wnd()) { printf("usage or no running instance\n"); return 1; }
    double seconds = _wtof(argv[1]);
    fs::path pics = argv[2], src = argv[3], cfg = argv[4];
    unsigned seed = argc > 5 ? unsigned(_wtoi(argv[5])) : 1;
    DWORD pid = 0;
    GetWindowThreadProcessId(wnd(), &pid);
    HANDLE proc = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | SYNCHRONIZE, FALSE, pid);
    std::vector<fs::path> sources;
    for (auto& e : fs::directory_iterator(src)) if (e.is_regular_file()) sources.push_back(e.path());

    std::atomic<bool> stop{false};
    std::atomic<int> fileOps{0}, cfgOps{0};
    std::thread churn([&] {
        std::mt19937 r(seed);
        std::error_code ec;
        while (!stop) {
            fs::path dir = r() % 3 ? pics : pics / (L"sub" + std::to_wstring(r() % 5));
            if (dir != pics) fs::create_directories(dir, ec);
            if (r() % 40 == 0) fs::remove_all(pics / (L"sub" + std::to_wstring(r() % 5)), ec);
            fs::path f = dir / (L"s" + std::to_wstring(r() % 60) + (r() % 2 ? L".jpg" : L".png"));
            switch (r() % 9) {
                case 0: case 1: case 2: fs::copy_file(sources[r() % sources.size()], f, fs::copy_options::overwrite_existing, ec); break;
                case 3: fs::remove(f, ec); break;
                case 4: if (fs::exists(f, ec)) fs::resize_file(f, r() % 50000, ec); break;
                case 5: { std::ofstream o(f, std::ios::binary); for (int i = 0; i < 3000; ++i) o.put(char(r())); break; }
                case 6: {   // flip bytes inside a real image
                    std::fstream o(f, std::ios::binary | std::ios::in | std::ios::out);
                    for (int i = 0; o && i < 40; ++i) { o.seekp(r() % 20000); o.put(char(r())); }
                    break;
                }
                case 7: fs::rename(f, pics / (L"s" + std::to_wstring(r() % 60) + L".jpg"), ec); break;
                case 8:
                    if (r() % 12 == 0) { fs::remove_all(pics, ec); Sleep(300); fs::create_directories(pics, ec); }
                    else if (r() % 3 == 0) {
                        std::ofstream o(cfg, std::ios::binary);
                        const char* hk[] = {"Strg+Alt+F11", "Strg+Alt+F10", "quatsch+", "+++", "", "F99", "Win"};
                        o << "hotkey = " << hk[r() % 7] << "\nfolder = ";
                        auto u = (r() % 6 ? pics : pics / L"missing").u8string();
                        o.write(reinterpret_cast<const char*>(u.data()), std::streamsize(u.size()));
                        const char* ch[] = {"off", "start", "daily", "daynight", "x"};
                        o << "\nchange = " << ch[r() % 5] << "\nday_start = " << r() % 26 << ":" << r() % 70 << "\nnight_start = " << r() % 24 << ":00";
                        o << "\nrenderer = " << (r() % 2 ? "gpu" : "software") << "\n";
                        for (unsigned i = r() % 60; i--;) o.put(char(r()));
                        ++cfgOps;
                    }
                    break;
            }
            ++fileOps;
            Sleep(15 + r() % 40);
        }
    });

    std::mt19937 r(seed + 1000);
    auto before = usage(proc);
    double t0 = nowMs(), worst = 0, nextPrint = t0 + 5000;
    long events = 0, toggles = 0;
    bool dead = false;
    static const WPARAM nav[] = {VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_PRIOR, VK_NEXT, VK_HOME, VK_END};
    while (nowMs() - t0 < seconds * 1000) {
        HWND h = wnd();
        if (!h || WaitForSingleObject(proc, 0) == WAIT_OBJECT_0) { dead = true; break; }
        unsigned k = r() % 100;

        if (r() % 8 == 0) {   // second row only (display scaling 100 %): tabs, colors, order, slider
            LPARAM at = MAKELPARAM(20 + r() % 1070, 60 + r() % 24);
            PostMessageW(h, WM_LBUTTONDOWN, 0, at);
            if (r() % 2) PostMessageW(h, WM_MOUSEMOVE, 0, at + 30);
            PostMessageW(h, WM_LBUTTONUP, 0, at);
            if (r() % 3 == 0) PostMessageW(h, WM_KEYDOWN, VK_TAB, 0);
        }
        if (r() % 25 == 0) {   // settings; the instance must run with --dry-run
            PostMessageW(h, WM_LBUTTONUP, 0, MAKELPARAM(1074, 29));
            for (unsigned i = r() % 12; i--;) {
                if (r() % 2) PostMessageW(h, WM_LBUTTONUP, 0, MAKELPARAM(250 + r() % 420, 98 + r() % 330));
                else PostMessageW(h, WM_KEYDOWN, r() % 3 ? nav[r() % 4] : r() % 2 ? VK_RETURN : VK_F13 + r() % 9, 0);
            }
            if (r() % 2) PostMessageW(h, WM_TIMECHANGE, 0, 0);
        }
        if (r() % 40 == 0) {   // an update is ready; with --dry-run installing it always fails
            PostMessageW(h, WM_APP + 14, 9 << 20, 0);
            if (r() % 2) PostMessageW(h, WM_LBUTTONUP, 0, MAKELPARAM(745, 29));
        }
        if (k < 8) { PostMessageW(h, IsWindowVisible(h) ? WM_KEYDOWN : WM_APP + 12, IsWindowVisible(h) ? VK_ESCAPE : 0, 0); ++toggles; }
        else if (k < 55) PostMessageW(h, WM_KEYDOWN, nav[r() % 8], 0);
        else if (k < 70) PostMessageW(h, WM_CHAR, L"s123450 \b\b\x7f"[r() % 11], 0);
        else if (k < 85) PostMessageW(h, WM_MOUSEWHEEL, MAKEWPARAM(0, short(int(r() % 5) * 120 - 240)), 0);
        else if (k < 97) PostMessageW(h, WM_MOUSEMOVE, 0, MAKELPARAM(r() % 1100, r() % 800));
        else if (k == 97) PostMessageW(h, WM_APP + 13, 0, 0);   // file names on/off
        else if (k == 98) { PostMessageW(h, WM_KEYDOWN, VK_SPACE, 0); Sleep(r() % 60); PostMessageW(h, WM_KEYDOWN, nav[r() % 8], 0); Sleep(r() % 60); PostMessageW(h, WM_KEYUP, VK_SPACE, 0); }
        else PostMessageW(h, r() % 2 ? WM_DISPLAYCHANGE : WM_PAINT, 0, 0);
        ++events;
        // UI thread responsiveness: round trip of an empty message
        double a = nowMs();
        DWORD_PTR res;
        if (!SendMessageTimeoutW(h, WM_NULL, 0, 0, SMTO_NORMAL, 5000, &res)) { printf("UI thread hung > 5 s\n"); dead = true; break; }
        worst = std::max(worst, nowMs() - a);
        if (nowMs() > nextPrint) {
            auto u = usage(proc);
            printf("  %3.0f s  %6.1f MB  handles %lu  gdi %lu  user %lu\n", (nowMs() - t0) / 1000, u.mb, u.handles, u.gdi, u.user);
            fflush(stdout);
            nextPrint += 5000;
        }
        Sleep(r() % 12);
    }
    stop = true;
    churn.join();
    if (dead) {
        DWORD code = 0;
        GetExitCodeProcess(proc, &code);
        printf("FAILED: process gone or hung, exit code 0x%08lx, seed %u\n", code, seed);
        return 1;
    }
    if (IsWindowVisible(wnd())) PostMessageW(wnd(), WM_KEYDOWN, VK_ESCAPE, 0);
    Sleep(4000);
    auto after = usage(proc);
    printf("OK: %ld events, %ld open/close, %d file changes, %d config changes; worst UI response %.1f ms\n", events, toggles,
           fileOps.load(), cfgOps.load(), worst);
    printf("private memory %.1f -> %.1f MB, handles %lu -> %lu, gdi %lu -> %lu, user %lu -> %lu\n", before.mb, after.mb,
           before.handles, after.handles, before.gdi, after.gdi, before.user, after.user);
}
