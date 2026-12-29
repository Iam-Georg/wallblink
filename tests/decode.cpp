// Checks picture decoding with AddressSanitizer (build with -fsanitize=address).
//   decode swap-handle|swap-memory <small.jpg> <large.jpg> <temp file>
//       replaces the file between reading its size and its pixels.
//       swap-handle shows the Windows codec reading out of bounds, swap-memory is what Wallblink does.
//   decode race-handle|race-memory <picture dir> <seconds> <seed> <temp file>
//       the same while another thread keeps overwriting the file at random moments
//   decode fuzz <picture dir> <seconds> <seed>
//       decodes randomly damaged pictures from memory
#include "../src/util.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <atomic>
#include <iterator>
#include <random>
#include <thread>
#include <wincodec.h>
namespace fs = std::filesystem;
using Bytes = std::vector<BYTE>;

static ComPtr<IWICImagingFactory> wic;

static Bytes readAll(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(in)), {});
}
static void writeInPlace(const fs::path& p, const Bytes& b) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 7, nullptr, OPEN_ALWAYS, 0, nullptr);
    DWORD n = 0;
    WriteFile(h, b.data(), DWORD(b.size()), &n, nullptr);
    SetEndOfFile(h);
    CloseHandle(h);
}
static ComPtr<IWICBitmapDecoder> fromMemory(Bytes& b) {
    ComPtr<IWICStream> st;
    ComPtr<IWICBitmapDecoder> d;
    if (b.empty() || FAILED(wic->CreateStream(&st)) || FAILED(st->InitializeFromMemory(b.data(), DWORD(b.size())))) return d;
    wic->CreateDecoderFromStream(st.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &d);
    return d;
}

// Same scaling as in thumbs.cpp. `between` runs after the size is known.
template <class F> static HRESULT scale(IWICBitmapDecoder* d, WICBitmapInterpolationMode mode, F between) {
    ComPtr<IWICBitmapFrameDecode> f;
    ComPtr<IWICBitmapScaler> s;
    ComPtr<IWICBitmapSource> out;
    UINT w = 0, h = 0;
    HRESULT hr = d->GetFrame(0, &f);
    if (FAILED(hr) || FAILED(hr = f->GetSize(&w, &h))) return hr;
    if (!w || !h || uint64_t(w) * h > 100'000'000) return E_FAIL;
    UINT tw = std::max(1u, w / 3), th = std::max(1u, h / 3);
    if (FAILED(hr = wic->CreateBitmapScaler(&s)) || FAILED(hr = s->Initialize(f.Get(), tw, th, mode)) ||
        FAILED(hr = WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, s.Get(), &out)))
        return hr;
    between();
    std::vector<uint32_t> px(size_t(tw) * th);
    return out->CopyPixels(nullptr, tw * 4, UINT(px.size() * 4), reinterpret_cast<BYTE*>(px.data()));
}

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (argc < 5) return 1;
    std::wstring mode = argv[1];
    if (mode.starts_with(L"swap")) {
        Bytes a = readAll(argv[2]), b = readAll(argv[3]);
        for (int order = 0; order < 2; ++order, std::swap(a, b)) {
            writeInPlace(argv[4], a);
            HANDLE h = CreateFileW(argv[4], GENERIC_READ, 7, nullptr, OPEN_EXISTING, 0, nullptr);
            ComPtr<IWICBitmapDecoder> d;
            Bytes data;
            if (mode == L"swap-handle") wic->CreateDecoderFromFileHandle(ULONG_PTR(h), nullptr, WICDecodeMetadataCacheOnDemand, &d);
            else { data = readAll(argv[4]); d = fromMemory(data); }
            HRESULT hr = d ? scale(d.Get(), WICBitmapInterpolationMode(4), [&] { writeInPlace(argv[4], b); }) : E_FAIL;
            printf("order %d: 0x%08lx\n", order, (unsigned long)hr);
            fflush(stdout);
            d.Reset();
            CloseHandle(h);
        }
        printf("OK\n");
        return 0;
    }
    std::vector<Bytes> src;
    for (auto& e : fs::directory_iterator(argv[2])) if (e.is_regular_file()) src.push_back(readAll(e.path()));
    std::mt19937 r(unsigned(_wtoi(argv[4])));
    double end = nowMs() + _wtof(argv[3]) * 1000;
    long ok = 0, bad = 0;
    if (mode.starts_with(L"race")) {
        fs::path tmp = argv[5];
        writeInPlace(tmp, src[0]);
        std::atomic<bool> stop{false};
        std::thread w([&] {
            std::mt19937 q(unsigned(_wtoi(argv[4])) + 7);
            while (!stop) {
                const Bytes& b = src[q() % src.size()];
                writeInPlace(tmp, q() % 4 ? b : Bytes(b.begin(), b.begin() + ptrdiff_t(q() % b.size())));
                Sleep(q() % 25);
            }
        });
        while (nowMs() < end) {
            HANDLE h = CreateFileW(tmp.c_str(), GENERIC_READ, 7, nullptr, OPEN_EXISTING, 0, nullptr);
            ComPtr<IWICBitmapDecoder> d;
            Bytes data;
            if (mode == L"race-handle") wic->CreateDecoderFromFileHandle(ULONG_PTR(h), nullptr, WICDecodeMetadataCacheOnDemand, &d);
            else { data = readAll(tmp); d = fromMemory(data); }
            HRESULT hr = d ? scale(d.Get(), r() % 2 ? WICBitmapInterpolationModeFant : WICBitmapInterpolationMode(4), [] {}) : E_FAIL;
            ++(SUCCEEDED(hr) ? ok : bad);
            d.Reset();
            CloseHandle(h);
        }
        stop = true;
        w.join();
    }
    while (nowMs() < end) {
        Bytes b = src[r() % src.size()];
        size_t head = r() % 2 ? std::min<size_t>(b.size(), 1000) : b.size();   // often aim at the header
        for (int n = 1 + int(r() % 30); n--;) b[r() % head] = BYTE(r());
        if (r() % 4 == 0) b.resize(1 + r() % b.size());
        auto d = fromMemory(b);
        HRESULT hr = d ? scale(d.Get(), r() % 2 ? WICBitmapInterpolationModeFant : WICBitmapInterpolationMode(4), [] {}) : E_FAIL;
        ++(SUCCEEDED(hr) ? ok : bad);
    }
    printf("OK: %ld decoded, %ld rejected\n", ok, bad);
}
