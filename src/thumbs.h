// Thumbnail generation and disk cache on background threads.
#pragma once
#include "colors.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <wincodec.h>

struct ThumbJob {
    uint64_t key = 0;       // hash of path, modification time and size
    std::wstring path;
    int w = 0, h = 0;       // target size in pixels
    bool screen = false;    // screen-sized copy for fast setting instead of a thumbnail
    bool color = false;     // colors of this picture are not known yet
    int sw = 0, sh = 0;     // screen size: a prepared copy is much faster to shrink than a large original
};

struct ThumbResult {
    enum Status { Ok, Broken, Busy };
    uint64_t key = 0;
    int w = 0, h = 0;
    bool preview = false;
    bool analyzed = false;    // color is valid
    bool colorOnly = false;   // prepared in the background, without pixels
    PictureColor color;
    Status status = Broken;
    std::vector<uint32_t> px;   // BGRA, premultiplied, corners already rounded
};

class ThumbPool {
public:
    void start(HWND notify, UINT msg, std::wstring cacheDir, std::wstring screenDir);
    // Path of the prepared copy for screen size w x h; empty if there is none.
    std::wstring screenCopy(uint64_t key, int w, int h) const;
    void stop();

    // Visible pictures: highest priority. cancelHot returns the jobs that have not started yet.
    std::vector<uint64_t> cancelHot();
    void setHot(std::vector<ThumbJob> jobs, float cornerRadius);
    // Full-screen preview, comes before everything else. A new request replaces one that has not started yet.
    void setPreview(ThumbJob job);
    void cancelPreview();
    // All pictures: only fills the disk cache, then removes orphaned files.
    void setCold(std::vector<ThumbJob> jobs, std::vector<uint64_t> allKeys);

    std::vector<ThumbResult> takeResults();

private:
    void run();
    void post(ThumbResult&& r);
    std::wstring cachePath(const ThumbJob& j) const;
    ThumbResult::Status generate(IWICImagingFactory* wic, const ThumbJob& j, std::vector<uint32_t>& px);
    // From the cache, or newly made and added to the cache
    ThumbResult::Status obtain(IWICImagingFactory* wic, const ThumbJob& j, std::vector<uint32_t>& px);
    bool loadCached(IWICImagingFactory* wic, const ThumbJob& j, std::vector<uint32_t>& px);
    void saveCached(IWICImagingFactory* wic, const ThumbJob& j, std::vector<uint32_t>& px, int w = 0, int h = 0);
    void prune(const std::wstring& dir, const std::vector<uint64_t>& keep);
    void makeScreenCopy(IWICImagingFactory* wic, const ThumbJob& j);

    HWND notify_ = nullptr;
    UINT msg_ = 0;
    std::wstring dir_, screenDir_;
    std::vector<std::thread> threads_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<ThumbJob> hot_, cold_, preview_;
    std::vector<uint64_t> pruneKeep_;
    bool prunePending_ = false;
    int coldRunning_ = 0;
    float radius_ = 0;
    bool stop_ = false;
    std::mutex rm_;
    std::vector<ThumbResult> results_;
};
