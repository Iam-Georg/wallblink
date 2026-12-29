// Tray icon on its own thread: a hanging Explorer cannot block the window this way.
#pragma once
#include "util.h"
#include <functional>
#include <future>
#include <shellapi.h>
#include <thread>

class Tray {
public:
    std::function<void()> onOpen, onFolder, onChooseFolder, onStarter, onNames, onMotion, onQuit;
    std::function<bool()> starterActive, namesShown, motionShown;

    void start(HINSTANCE inst);
    void stop();
    void setTip(const std::wstring& hotkey);
    void notify(const std::wstring& text);

private:
    static LRESULT CALLBACK wndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT, WPARAM, LPARAM);
    void add();
    void menu();

    HINSTANCE inst_ = nullptr;
    HWND hwnd_ = nullptr;
    HICON icon_ = nullptr;
    UINT taskbarCreated_ = 0;
    std::wstring tip_ = L"Wallblink";
    std::thread t_;
};
