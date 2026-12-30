// The picker window: layout, drawing, input. Runs entirely on the UI thread.
#pragma once
#include "config.h"
#include "gfx.h"
#include "icons.h"
#include "system.h"
#include "thumbs.h"
#include <functional>
#include <memory>
#include <unordered_map>
#include <unordered_set>

class Picker {
public:
    static constexpr UINT WM_THUMBS = WM_APP + 1;

    std::function<void(const std::wstring& path)> onPick;   // original or prepared copy
    std::function<void()> onChooseFolder;      // Ctrl+O
    std::function<void(UINT msg, WPARAM w)> onMessage;   // WM_APP+10 and above
    std::function<void(const std::wstring& file, std::vector<std::wstring> lines)> onSave;   // write in the background
    std::function<bool()> motion;              // are animations wanted? Asked each time the window opens
    std::function<void(bool show)> onNames;    // file names were switched on or off
    std::function<void(Sort)> onSort;          // changed in the window
    std::function<void(int)> onColumns;
    std::function<void(std::wstring key, std::wstring value)> onSetting;   // changed on the settings page
    std::function<void(bool on)> onAutostart;
    std::function<void()> onUpdate;            // "Restart to update" was clicked
    bool canUpdate = true;                     // false hides the setting
    std::wstring dataDir;                      // favorites.txt, history.txt, usage.txt, colors.txt and auto.txt are kept here
    std::wstring starterDir;                   // folder of the built-in pictures, shown under a friendly name

    bool create(HINSTANCE inst, const std::wstring& cacheDir, const std::wstring& screenDir, bool hardware);
    void destroy();
    HWND hwnd() const { return hwnd_; }

    void setFiles(std::vector<FileEntry> files, std::wstring folder);
    void show(double t0);
    void hide(bool restoreFocus);
    void toggle(double t0) { visible_ ? hide(true) : show(t0); }
    void setStatus(std::wstring s);
    void setHardware(bool on);
    void setNames(bool show);
    void toggleNames();
    void setSort(Sort s);
    void setColumns(int n);
    void setUpdate(std::wstring version);   // this version is ready to install, empty = none
    void setConfig(const Config& c);   // at the start and after each change of the file

    // Message loop; sleeps completely when idle.
    int run();

private:
    enum class State { None, Queued, Ready, Broken };
    struct Item {
        FileEntry f;
        std::wstring stem, lower;
        State state = State::None;
        ComPtr<ID2D1Bitmap1> bmp;
        ComPtr<IDWriteTextLayout> label;
        float fade = 0;
        // Animations, all from 0 to 1
        float glow = 0;      // highlight border fading out after the highlight moved on
        float ring = 1;      // highlight border springing into place
        float hover = 0;     // mouse is over the picture
        float pop = 1;       // star was just set
        int busyTries = 0;
        int order = 0;       // position by name
        int uses = 0;        // how often it was picked
        bool fav = false;
        bool analyzed = false;   // color is known
        PictureColor color;
    };
    using ItemPtr = std::shared_ptr<Item>;

    struct Layout {
        int dpi = 0, cols = 4, rows = 4;
        int tileW = 0, tileH = 0, gap = 0, pad = 0, labelH = 0, searchH = 0, headH = 0, rowH = 0;
        int w = 0, h = 0, viewH = 0;
        float s = 1;
    };

    static LRESULT CALLBACK wndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT, WPARAM, LPARAM);
    void onKey(WPARAM vk);
    void onChar(wchar_t c);
    void onThumbs();

    Layout computeLayout(const MONITORINFO& mi, UINT dpi) const;
    void place(int top = INT_MIN);   // center the window on the monitor in mi_, or keep this top edge
    void applyLayout(const Layout& l);
    void applyFilter(bool resetSelection);
    void select(int i, bool snap = false);
    void scrollTo(float y, bool snap);
    float maxScroll() const;
    int hitTest(POINT p) const;
    enum Btn { NoBtn, FolderBtn, NamesBtn, RandomBtn, UndoBtn, SortBtn, SizeBtn, GearBtn, UpdateBtn, BtnCount, CellBtn = 20, DotBtn = 100, TabBtn = 200 };   // everything but the pictures
    enum Part { NoPart, StarPart, EyePart };   // on a picture
    int overButton(POINT p) const;   // Btn, CellBtn + index in cells_, DotBtn + index in dots_ or TabBtn + index in tabs_
    Part overPart(POINT p, int viewIndex) const;
    void click(int b);
    void relayout();                 // after a change of the picture size or the file names
    void changeColumns(int n);       // by the user
    void slideTo(int x);             // slider for the picture size
    void changeSort();
    void setTab(const std::wstring& name);
    void nextTab(int step);
    void setHue(int hue);            // -1 = all colors
    void refilter();
    void rebuildDots();
    void saveColors();
    void drawBar(ID2D1DeviceContext* dc);
    uint32_t ringColor(const Item* it) const;
    void updateHover(POINT p);
    void drawTip(ID2D1DeviceContext* dc);
    void readCurrent();     // read the active wallpaper from Windows
    void selectCurrent();   // move the highlight to the active wallpaper
    void pick(int viewIndex);
    void pickRandom(bool favorites);
    void undo();
    void setCurrent(const std::wstring& path);   // which of our pictures is this wallpaper?

    void toggleFavorite(int viewIndex);
    void sortItems();   // favorites first, then in the chosen order

    // Full-screen preview: a plain window that never takes the focus
    static LRESULT CALLBACK previewProc(HWND, UINT, WPARAM, LPARAM);
    void startPreview(int viewIndex);
    void showPreview(ThumbResult&& r);
    void endPreview();

    ThumbJob thumbJob(const Item& it) const;
    void requestThumbs();
    void releaseThumbs(bool all);
    void prefetchAll();
    SIZE screen_{};   // largest monitor width and height in pixels
    bool ensureGfx();
    void dropGfx();
    void render(UINT sync);
    void draw(ID2D1DeviceContext* dc);
    void drawGrid(ID2D1DeviceContext* dc);
    void drawHeader(ID2D1DeviceContext* dc);

    // Settings page, see settings.cpp
    enum CellKind { Option, Button, Fixed };
    struct Cell {
        int id, value;   // setting and what a click does
        int row;
        bool on;
        CellKind kind;
        std::wstring text;
        ComPtr<IDWriteTextLayout> layout;
        float w;
        D2D1_RECT_F rc;
    };
    void openSettings(bool open);
    void rebuildSettings();
    void activate(int id, int value);
    void settingsKey(WPARAM vk);
    void captureHotkey(WPARAM vk);
    void drawSettings(ID2D1DeviceContext* dc);
    void chooseDayNight(int which);
    void chosen(const std::wstring& path);
    void startUpdate();
    std::wstring update_;        // version that is ready
    bool updating_ = false;
    Config cfg_;                 // as shown on the page
    bool configured_ = false;
    bool settings_ = false;      // the page is open
    bool autostart_ = false;
    bool capturing_ = false;     // waiting for a new hotkey
    bool eatChar_ = false;       // ignore characters of the captured key
    int chooseFor_ = 0;          // choosing the picture for the day (1) or the night (2)
    std::vector<std::wstring> rows_;
    std::vector<Cell> cells_;
    std::wstring note_;          // problem shown below the settings
    int focusRow_ = -1, focusValue_ = 0;   // keyboard
    float settingsA_ = 1;

    // Automatic change
    static constexpr UINT_PTR kAutoTimer = 3;
    std::wstring autoPeriod(int* minutesLeft) const;
    void autoDone();
    void autoEdited();
    void autoCheck();
    std::wstring autoDone_;      // last period in which the wallpaper was changed or picked
    bool startPending_ = false;
    std::wstring remember(const std::wstring& original, uint64_t key);   // before setting: undo history, check mark; returns what to set
    static size_t randomIndex(size_t n);
    void invalidate();
    D2D1_POINT_2F tilePos(int i) const;

    HWND hwnd_ = nullptr;
    HWND prevFg_ = nullptr;
    bool hardware_ = true;
    bool names_ = true;
    bool visible_ = false;
    bool dirty_ = false;

    Gfx gfx_;
    ComPtr<IDWriteFactory> dw_;
    ComPtr<IDWriteTextFormat> fLabel_, fSearch_, fInfo_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    ComPtr<ID2D1PathGeometry> corners_;   // area outside the rounded window corners
    IconSet icons_;
    void buildCorners();
    ThumbPool pool_;

    Layout lay_;
    std::wstring folder_;
    std::vector<ItemPtr> items_;
    std::vector<ItemPtr> view_;
    std::unordered_map<uint64_t, ItemPtr> byKey_;
    std::wstring filter_, status_;

    struct Tab {
        std::wstring name;   // subfolder, empty = all pictures
        ComPtr<IDWriteTextLayout> text;
        float w = 0;
        D2D1_RECT_F rc{};
    };
    std::vector<Tab> tabs_;      // empty if there are no subfolders
    std::wstring tab_;
    float tabX_ = 0;             // moved to the left by this much if they do not fit
    std::vector<int> dots_;      // hues that occur in this folder
    D2D1_RECT_F dotRc_[HueCount]{};
    int hue_ = -1;
    Sort sort_ = Sort::Name;
    int columns_ = kDefaultColumns;
    float trackL_ = 0, trackR_ = 0;   // slider
    bool sizing_ = false;             // slider is being dragged
    int wheel_ = 0;                   // Ctrl+wheel, not yet a whole notch
    std::unordered_map<std::wstring, int> uses_;          // by path in lower case, from all folders
    std::unordered_map<uint64_t, PictureColor> colors_;   // by key

    std::unordered_set<std::wstring> favs_;   // paths in lower case, from all folders
    bool resort_ = false;                     // favorites changed; sorted when the window closes
    std::vector<std::wstring> history_;       // earlier wallpapers, newest last
    std::wstring wallpaper_;                  // path of the active wallpaper as Windows knows it

    HWND preview_ = nullptr;
    MONITORINFO mi_{};    // monitor the window is on
    bool previewing_ = false, previewMouse_ = false;
    bool typing_ = false;   // the last key was part of the search, so Space is a space
    uint64_t previewKey_ = 0;
    double previewT0_ = 0;
    ThumbResult shown_;

    uint64_t inUse_ = 0;     // key of the prepared copy that Windows currently uses, from any folder
    uint64_t current_ = 0;   // key of the active wallpaper, 0 = not in this folder
    int sel_ = 0, hover_ = -1;
    int hot_ = NoBtn;        // button under the mouse, see overButton()
    Part part_ = NoPart;
    bool tracking_ = false;  // Windows reports when the mouse leaves the window
    D2D1_RECT_F btn_[BtnCount]{};
    POINT lastMouse_{-1, -1};
    float scroll_ = 0, scrollTarget_ = 0;
    double lastFrame_ = 0;

    // Animations; input never waits for them
    // The mouse is a lamp behind the pictures: borders near it light up, weaker with distance.
    ComPtr<ID2D1RadialGradientBrush> light_;
    void buildLight(uint32_t color);
    bool colorLight_ = true;
    uint32_t lightColor_ = 0;                           // of the brush light_
    uint32_t lampFrom_ = 0, lampTo_ = 0, lampNow_ = 0;  // fades from picture to picture
    float lampMix_ = 1;
    D2D1_POINT_2F lamp_{};           // position of the lamp
    bool lampOn_ = false;            // off while the keyboard is used
    float lampA_ = 0;
    bool byMouse_ = false;           // the highlight was moved by the mouse, not by a key

    bool animate_ = true;
    float openMs_ = 1e6f;            // time since the window opened
    float hotA_[BtnCount]{};         // background of the buttons in the top bar
    float tipA_ = 0, checkA_ = 1, undoA_ = 1, labelA_ = 1;
    uint64_t shownCurrent_ = 0;      // picture with the check mark in the last frame
    const Item* lastSel_ = nullptr;  // highlighted picture in the last frame, only compared

    // Measurements for --log
    std::vector<float> frameTimes_, renderTimes_;
};
