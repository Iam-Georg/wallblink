// Windows integration: list pictures, set the wallpaper, run actions in the background.
#pragma once
#include "util.h"
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

struct FileEntry {
    std::wstring name;   // file name with extension
    std::wstring path;
    uint64_t key = 0;    // hash of path, modification time and size
    std::wstring tab;    // subfolder directly below the picture folder, empty = in the folder itself
    uint64_t added = 0;  // created or changed, whichever is later
};

// Reads the folder and its subfolders, naturally sorted by name. Hidden folders, links and `skip` are left out.
// cancel is asked before each folder.
std::vector<FileEntry> scanFolder(const std::wstring& folder, const std::wstring& skip, const std::function<bool()>& cancel);

// Sets the picture on all monitors in "Fill" mode. May take a while -> never call on the UI thread.
HRESULT setWallpaper(const std::wstring& path);

// A game, a video or a presentation fills the screen.
bool fullScreenAppRunning();

// UTF-8 text files with one entry per line. Writing replaces the file in one step.
std::vector<std::wstring> readLines(const std::wstring& file);
bool writeLines(const std::wstring& file, const std::vector<std::wstring>& lines);

// Runs slow shell calls one after another, away from the UI thread.
class ActionThread {
public:
    void start();
    void stop();
    void post(std::function<void()> f);

private:
    std::thread t_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> q_;
    bool stop_ = false;
};
