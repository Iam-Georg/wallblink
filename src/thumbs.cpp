#include "thumbs.h"
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace {

constexpr int kWorkers = 4;
constexpr int kMaxCold = 2;   // background preparation uses at most two cores

struct FileHandle {
    HANDLE h;
    explicit FileHandle(HANDLE x) : h(x) {}
    ~FileHandle() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;
};

// Opens read-only and still lets others write, rename and delete.
HANDLE openShared(const std::wstring& path) {
    return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
}

// Reads the whole file first and decodes from memory. WIC decodes lazily: if another program overwrites the file
// between reading its size and its pixels, the Windows codec reads out of bounds. `data` must outlive `dec`.
enum class Load { Ok, Busy, Broken };
Load openPicture(IWICImagingFactory* wic, const std::wstring& path, std::vector<BYTE>& data, ComPtr<IWICBitmapDecoder>& dec) {
    FileHandle f(openShared(path));
    if (f.h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION ? Load::Busy : Load::Broken;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(f.h, &size) || size.QuadPart <= 0 || size.QuadPart > 512ll << 20) return Load::Broken;
    data.resize(size_t(size.QuadPart));
    size_t have = 0;
    for (DWORD n = 0; have < data.size(); have += n)
        if (!ReadFile(f.h, data.data() + have, DWORD(std::min(data.size() - have, size_t(1) << 20)), &n, nullptr) || !n) break;
    if (!have) return Load::Broken;
    ComPtr<IWICStream> st;
    if (FAILED(wic->CreateStream(&st)) || FAILED(st->InitializeFromMemory(data.data(), DWORD(have))) ||
        FAILED(wic->CreateDecoderFromStream(st.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec)))
        return Load::Broken;
    return Load::Ok;
}

WICBitmapTransformOptions exifTransform(IWICBitmapFrameDecode* frame) {
    ComPtr<IWICMetadataQueryReader> q;
    if (FAILED(frame->GetMetadataQueryReader(&q))) return WICBitmapTransformRotate0;
    PROPVARIANT v;
    PropVariantInit(&v);
    USHORT o = 1;
    if (SUCCEEDED(q->GetMetadataByName(L"/app1/ifd/{ushort=274}", &v)) && v.vt == VT_UI2) o = v.uiVal;
    PropVariantClear(&v);
    switch (o) {
        case 2: return WICBitmapTransformFlipHorizontal;
        case 3: return WICBitmapTransformRotate180;
        case 4: return WICBitmapTransformFlipVertical;
        case 5: return WICBitmapTransformOptions(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
        case 6: return WICBitmapTransformRotate90;
        case 7: return WICBitmapTransformOptions(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
        case 8: return WICBitmapTransformRotate270;
        default: return WICBitmapTransformRotate0;
    }
}

// Rounds the corners in the pixels themselves, so drawing stays a plain 1:1 copy.
void bakeCorners(std::vector<uint32_t>& px, int w, int h, float r) {
    int n = std::min({int(std::ceil(r)), w / 2, h / 2});
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            float dx = r - (x + 0.5f), dy = r - (y + 0.5f);
            float a = std::clamp(r - std::sqrt(dx * dx + dy * dy) + 0.5f, 0.0f, 1.0f);
            if (a >= 1.0f) continue;
            for (int i : {y * w + x, y * w + w - 1 - x, (h - 1 - y) * w + x, (h - 1 - y) * w + w - 1 - x}) {
                uint32_t p = px[i];
                auto m = [&](int s) { return uint32_t(float((p >> s) & 255) * a + 0.5f) << s; };
                px[i] = m(0) | m(8) | m(16) | m(24);
            }
        }
}

} // namespace

void ThumbPool::start(HWND notify, UINT msg, std::wstring cacheDir, std::wstring screenDir) {
    screenDir_ = std::move(screenDir);
    notify_ = notify;
    msg_ = msg;
    dir_ = std::move(cacheDir);
    for (int i = 0; i < kWorkers; ++i) threads_.emplace_back([this] { run(); });
}

void ThumbPool::stop() {
    {
        std::lock_guard l(m_);
        stop_ = true;
        hot_.clear();
        cold_.clear();
        preview_.clear();
    }
    cv_.notify_all();
    for (auto& t : threads_) t.join();
    threads_.clear();
}

std::vector<uint64_t> ThumbPool::cancelHot() {
    std::lock_guard l(m_);
    std::vector<uint64_t> k;
    for (auto& j : hot_) k.push_back(j.key);
    hot_.clear();
    return k;
}

void ThumbPool::setHot(std::vector<ThumbJob> jobs, float cornerRadius) {
    {
        std::lock_guard l(m_);
        hot_.assign(std::make_move_iterator(jobs.begin()), std::make_move_iterator(jobs.end()));
        radius_ = cornerRadius;
    }
    cv_.notify_all();
}

void ThumbPool::setPreview(ThumbJob job) {
    {
        std::lock_guard l(m_);
        preview_.clear();
        preview_.push_back(std::move(job));
    }
    cv_.notify_all();
}

void ThumbPool::cancelPreview() {
    std::lock_guard l(m_);
    preview_.clear();
}

void ThumbPool::setCold(std::vector<ThumbJob> jobs, std::vector<uint64_t> allKeys) {
    {
        std::lock_guard l(m_);
        cold_.assign(std::make_move_iterator(jobs.begin()), std::make_move_iterator(jobs.end()));
        pruneKeep_ = std::move(allKeys);
        prunePending_ = !pruneKeep_.empty();   // an empty/missing folder does not clear the cache
    }
    cv_.notify_all();
}

std::vector<ThumbResult> ThumbPool::takeResults() {
    std::lock_guard l(rm_);
    return std::exchange(results_, {});
}

void ThumbPool::post(ThumbResult&& r) {
    bool first;
    {
        std::lock_guard l(rm_);
        first = results_.empty();
        results_.push_back(std::move(r));
    }
    if (first) PostMessageW(notify_, msg_, 0, 0);
}

std::wstring ThumbPool::cachePath(const ThumbJob& j) const {
    wchar_t b[64];
    swprintf(b, 64, L"\\%016llx_%dx%d.jpg", static_cast<unsigned long long>(j.key), j.w, j.h);
    return (j.screen ? screenDir_ : dir_) + b;
}

std::wstring ThumbPool::screenCopy(uint64_t key, int w, int h) const {
    std::wstring p = cachePath({key, L"", w, h, true});
    return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES ? p : L"";
}

void ThumbPool::run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        ComPtr<IWICImagingFactory> wic;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        for (;;) {
            ThumbJob job;
            bool hot = false, preview = false, doPrune = false;
            float radius = 0;
            std::vector<uint64_t> keep;
            {
                std::unique_lock l(m_);
                cv_.wait(l, [&] {
                    return stop_ || !preview_.empty() || !hot_.empty() || (!cold_.empty() && coldRunning_ < kMaxCold) ||
                           (prunePending_ && cold_.empty() && coldRunning_ == 0);
                });
                if (stop_) break;
                if (!preview_.empty()) {
                    hot = preview = true;
                    job = std::move(preview_.front());
                    preview_.pop_front();
                } else if (!hot_.empty()) {
                    hot = true;
                    job = std::move(hot_.front());
                    hot_.pop_front();
                    radius = radius_;
                } else if (!cold_.empty()) {
                    job = std::move(cold_.front());
                    cold_.pop_front();
                    ++coldRunning_;
                } else {
                    doPrune = true;
                    prunePending_ = false;
                    keep = std::move(pruneKeep_);
                    ++coldRunning_;
                }
            }
            // Preparation runs with low CPU and IO priority (does not disturb games).
            if (!hot) SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);

            if (doPrune) {
                prune(dir_, keep);
                prune(screenDir_, keep);
                HeapCompact(GetProcessHeap(), 0);
            } else if (wic && job.screen) {
                if (GetFileAttributesW(cachePath(job).c_str()) == INVALID_FILE_ATTRIBUTES) makeScreenCopy(wic.Get(), job);
            } else if (wic) {
                ThumbResult r;
                r.key = job.key;
                r.w = job.w;
                r.h = job.h;
                if (preview) {
                    r.preview = true;
                    r.status = generate(wic.Get(), job, r.px);
                    post(std::move(r));
                } else if (hot) {
                    r.status = obtain(wic.Get(), job, r.px);
                    if (r.status == ThumbResult::Ok) {
                        if (job.color) { r.color = analyzeColor(r.px); r.analyzed = true; }
                        bakeCorners(r.px, r.w, r.h, radius);
                    } else {
                        r.px.clear();
                    }
                    post(std::move(r));
                } else if (job.color || GetFileAttributesW(cachePath(job).c_str()) == INVALID_FILE_ATTRIBUTES) {
                    double t = nowMs();
                    r.status = obtain(wic.Get(), job, r.px);
                    if (r.status == ThumbResult::Ok && job.color) { r.color = analyzeColor(r.px); r.analyzed = r.colorOnly = true; }
                    logf("thumb %.1f ms status=%d", nowMs() - t, int(r.status));
                    r.px = {};
                    if (r.status == ThumbResult::Broken || r.analyzed) post(std::move(r));
                }
            }

            if (!hot) {
                SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
                { std::lock_guard l(m_); --coldRunning_; }
                cv_.notify_all();
            }
        }
    }
    CoUninitialize();
}

ThumbResult::Status ThumbPool::generate(IWICImagingFactory* wic, const ThumbJob& j, std::vector<uint32_t>& px) {
    std::vector<BYTE> data;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    Load l = openPicture(wic, j.path, data, dec);
    if (l == Load::Busy) return ThumbResult::Busy;   // still being copied -> try again later
    if (l != Load::Ok || FAILED(dec->GetFrame(0, &frame))) return ThumbResult::Broken;

    UINT sw = 0, sh = 0;
    if (FAILED(frame->GetSize(&sw, &sh)) || !sw || !sh) return ThumbResult::Broken;

    auto tr = exifTransform(frame.Get());
    bool swap = (tr & 3) == WICBitmapTransformRotate90 || (tr & 3) == WICBitmapTransformRotate270;
    int tw = swap ? j.h : j.w, th = swap ? j.w : j.h;

    ComPtr<IWICBitmapSource> src = frame;
    double ratio = double(sw) / sh;
    if (ratio > 6 || ratio < 1.0 / 6) {   // crop extreme formats first, otherwise the scaled image gets huge
        double want = double(tw) / th;
        UINT cw = std::max(1u, std::min(sw, UINT(sh * want))), ch = std::max(1u, std::min(sh, UINT(sw / want)));
        WICRect rc{INT((sw - cw) / 2), INT((sh - ch) / 2), INT(cw), INT(ch)};
        ComPtr<IWICBitmapClipper> c;
        if (FAILED(wic->CreateBitmapClipper(&c)) || FAILED(c->Initialize(src.Get(), &rc))) return ThumbResult::Broken;
        src = c;
        sw = cw;
        sh = ch;
    }

    double s = std::max(double(tw) / sw, double(th) / sh);
    UINT zw = std::max(UINT(tw), UINT(std::lround(sw * s))), zh = std::max(UINT(th), UINT(std::lround(sh * s)));
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> conv;
    ComPtr<IWICBitmapClipper> clip;
    WICRect rc{INT(zw - tw) / 2, INT(zh - th) / 2, tw, th};
    if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(src.Get(), zw, zh, WICBitmapInterpolationModeFant)) ||
        FAILED(wic->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                WICBitmapPaletteTypeCustom)) ||
        FAILED(wic->CreateBitmapClipper(&clip)) || FAILED(clip->Initialize(conv.Get(), &rc)))
        return ThumbResult::Broken;

    ComPtr<IWICBitmapSource> out = clip;
    if (tr != WICBitmapTransformRotate0) {
        ComPtr<IWICBitmap> mem;
        ComPtr<IWICBitmapFlipRotator> rot;
        if (FAILED(wic->CreateBitmapFromSource(clip.Get(), WICBitmapCacheOnLoad, &mem)) ||
            FAILED(wic->CreateBitmapFlipRotator(&rot)) || FAILED(rot->Initialize(mem.Get(), tr)))
            return ThumbResult::Broken;
        out = rot;
    }
    px.resize(size_t(j.w) * j.h);
    if (FAILED(out->CopyPixels(nullptr, j.w * 4, UINT(px.size() * 4), reinterpret_cast<BYTE*>(px.data()))))
        return ThumbResult::Broken;
    for (auto& p : px) p |= 0xFF000000u;   // transparency on black
    return ThumbResult::Ok;
}

ThumbResult::Status ThumbPool::obtain(IWICImagingFactory* wic, const ThumbJob& j, std::vector<uint32_t>& px) {
    if (loadCached(wic, j, px)) return ThumbResult::Ok;
    ThumbResult::Status st = ThumbResult::Broken;
    if (j.sw) {
        ThumbJob copy = j;
        copy.path = screenCopy(j.key, j.sw, j.sh);
        if (!copy.path.empty()) st = generate(wic, copy, px);
    }
    if (st != ThumbResult::Ok) st = generate(wic, j, px);
    if (st == ThumbResult::Ok) saveCached(wic, j, px);
    return st;
}

bool ThumbPool::loadCached(IWICImagingFactory* wic, const ThumbJob& j, std::vector<uint32_t>& px) {
    FileHandle f(openShared(cachePath(j)));
    if (f.h == INVALID_HANDLE_VALUE) return false;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapSource> bgr;
    UINT w = 0, h = 0;
    if (FAILED(wic->CreateDecoderFromFileHandle(reinterpret_cast<ULONG_PTR>(f.h), nullptr,
                                                WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || int(w) != j.w || int(h) != j.h ||
        FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGR, frame.Get(), &bgr)))
        return false;
    px.resize(size_t(w) * h);
    if (FAILED(bgr->CopyPixels(nullptr, w * 4, UINT(px.size() * 4), reinterpret_cast<BYTE*>(px.data())))) return false;
    for (auto& p : px) p |= 0xFF000000u;
    return true;
}

void ThumbPool::saveCached(IWICImagingFactory* wic, const ThumbJob& j, std::vector<uint32_t>& px, int w, int h) {
    if (!w) { w = j.w; h = j.h; }
    std::wstring dst = cachePath(j), tmp = dst + L"." + std::to_wstring(GetCurrentThreadId()) + L".tmp";
    bool ok = false;
    {
        ComPtr<IWICBitmap> bmp;
        ComPtr<IWICBitmapSource> bgr;
        ComPtr<IWICStream> st;
        ComPtr<IWICBitmapEncoder> enc;
        ComPtr<IWICBitmapFrameEncode> fr;
        ComPtr<IPropertyBag2> props;
        if (SUCCEEDED(wic->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppBGR, w * 4, UINT(px.size() * 4),
                                                  reinterpret_cast<BYTE*>(px.data()), &bmp)) &&
            SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat24bppBGR, bmp.Get(), &bgr)) &&
            SUCCEEDED(wic->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(tmp.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &enc)) &&
            SUCCEEDED(enc->Initialize(st.Get(), WICBitmapEncoderNoCache)) &&
            SUCCEEDED(enc->CreateNewFrame(&fr, &props))) {
            PROPBAG2 opt[2]{};
            wchar_t quality[] = L"ImageQuality", chroma[] = L"JpegYCrCbSubsampling";
            opt[0].pstrName = quality;
            opt[1].pstrName = chroma;
            VARIANT v[2];
            VariantInit(&v[0]);
            VariantInit(&v[1]);
            v[0].vt = VT_R4;
            v[0].fltVal = j.screen ? 0.97f : 0.92f;
            v[1].vt = VT_UI1;
            v[1].bVal = WICJpegYCrCbSubsampling444;   // full color resolution
            props->Write(j.screen ? 2 : 1, opt, v);
            ok = SUCCEEDED(fr->Initialize(props.Get())) && SUCCEEDED(fr->WriteSource(bgr.Get(), nullptr)) &&
                 SUCCEEDED(fr->Commit()) && SUCCEEDED(enc->Commit());
        }
    }
    if (!ok || !MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(tmp.c_str());
}

// Removes cache files (only in our own cache folders) that no longer have a picture.
void ThumbPool::prune(const std::wstring& dir, const std::vector<uint64_t>& keep) {
    std::unordered_set<uint64_t> k(keep.begin(), keep.end());
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*.jpg").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        wchar_t* end = nullptr;
        uint64_t key = wcstoull(fd.cFileName, &end, 16);
        if (end == fd.cFileName + 16 && *end == L'_' && !k.count(key))
            DeleteFileW((dir + L"\\" + fd.cFileName).c_str());
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// Shrinks large originals so that they still just cover the screen (without cropping).
// Windows then no longer has to decode the original when setting it. Smaller pictures are skipped.
void ThumbPool::makeScreenCopy(IWICImagingFactory* wic, const ThumbJob& j) {
    double t0 = nowMs();
    std::vector<BYTE> data;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT sw = 0, sh = 0;
    if (openPicture(wic, j.path, data, dec) != Load::Ok ||
        FAILED(dec->GetFrame(0, &frame)) || FAILED(frame->GetSize(&sw, &sh)) || !sw || !sh)
        return;
    auto tr = exifTransform(frame.Get());
    bool swap = (tr & 3) == WICBitmapTransformRotate90 || (tr & 3) == WICBitmapTransformRotate270;
    double s = std::max(double(swap ? j.h : j.w) / sw, double(swap ? j.w : j.h) / sh);
    if (s >= 0.95) return;
    UINT w = UINT(std::ceil(sw * s - 0.001)), h = UINT(std::ceil(sh * s - 0.001));
    if (uint64_t(w) * h > 40'000'000) return;   // extreme panoramas

    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICBitmapSource> out;
    if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(frame.Get(), w, h, WICBitmapInterpolationMode(4 /* HighQualityCubic, missing in the MinGW header */))) ||
        FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, scaler.Get(), &out)))
        return;
    if (tr != WICBitmapTransformRotate0) {
        ComPtr<IWICBitmap> mem;
        ComPtr<IWICBitmapFlipRotator> rot;
        if (FAILED(wic->CreateBitmapFromSource(out.Get(), WICBitmapCacheOnLoad, &mem)) ||
            FAILED(wic->CreateBitmapFlipRotator(&rot)) || FAILED(rot->Initialize(mem.Get(), tr)))
            return;
        out = rot;
        if (swap) std::swap(w, h);
    }
    std::vector<uint32_t> px(size_t(w) * h);
    if (FAILED(out->CopyPixels(nullptr, w * 4, UINT(px.size() * 4), reinterpret_cast<BYTE*>(px.data())))) return;
    saveCached(wic, j, px, int(w), int(h));
    logf("screen copy %ux%u %.0f ms", w, h, nowMs() - t0);
}