// Config file, watching the config and the picture folder, autostart.
#pragma once
#include "system.h"

// "system" follows the Windows setting "Animation effects".
enum class Motion { System, On, Off };
bool motionActive(Motion m);

enum class Sort { Name, Newest, Used };
enum class Change { Off, Start, Daily, DayNight };   // automatic change
const wchar_t* changeName(Change c);
std::wstring timeText(int minutes);                  // 07:30
constexpr int kMinColumns = 3, kMaxColumns = 6, kDefaultColumns = 4;

struct Config {
    std::wstring hotkeyText = L"Win+Y";
    UINT mods = MOD_WIN, vk = 'Y';
    bool hotkeyValid = true;
    std::wstring folder;
    bool starter = false;   // no folder chosen: `folder` is the one with the built-in pictures
    bool gpu = false;
    bool names = true;      // file names below the pictures
    Motion motion = Motion::System;
    Sort sort = Sort::Name;
    int columns = kDefaultColumns;   // pictures per row
    bool colorLight = true;          // highlight in the color of the picture instead of white
    Change change = Change::Off;
    bool favoritesOnly = false;      // for Start and Daily
    std::wstring dayPicture, nightPicture;
    bool updates = true;             // look for a new version at the start
    int dayStart = 7 * 60, nightStart = 19 * 60;   // minutes after midnight
};

// Creates the file with default values if it is missing.
Config loadConfig(const std::wstring& file);

// Windows folder dialog; writes the chosen folder to the config. false = cancelled.
bool chooseFolder(const std::wstring& file);
// Writes the folder to the config. Empty = built-in starter pictures.
bool writeFolder(const std::wstring& file, const std::wstring& folder);
bool writeNames(const std::wstring& file, bool show);
bool writeMotion(const std::wstring& file, bool on);
bool writeSort(const std::wstring& file, Sort sort);
bool writeColumns(const std::wstring& file, int columns);
// Replaces only the line with this key, keeps everything else as it is.
bool writeValue(const std::wstring& file, const std::wstring& key, const std::wstring& value);

bool autostartEnabled();
void setAutostart(bool on);
// Updates the autostart entry if the .exe was moved.
void refreshAutostart();

// Reports new file lists and config changes via PostMessage. Sleeps otherwise.
class Watcher {
public:
    void start(HWND notify, UINT msgFiles, UINT msgConfig, std::wstring dataDir, std::wstring folder);
    void stop();
    void setFolder(std::wstring folder);
    std::vector<FileEntry> takeFiles(std::wstring& folder);

private:
    void run();
    std::thread t_;
    HWND notify_ = nullptr;
    UINT msgFiles_ = 0, msgConfig_ = 0;
    std::wstring dataDir_;
    HANDLE wake_ = nullptr;
    std::mutex m_;
    std::wstring folder_, filesFolder_;
    std::vector<FileEntry> files_;
    bool stop_ = false;
};
