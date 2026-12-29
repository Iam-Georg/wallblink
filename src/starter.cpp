#include "starter.h"
#include <cmath>
#include <d2d1.h>
#include <random>
#include <wincodec.h>

namespace {

struct Scene {
    const wchar_t* name;
    UINT32 dark, mid, light;
};
constexpr Scene kScenes[] = {
    {L"Aurora", 0x0B1D3A, 0x1FA38A, 0x7AF0B8},      {L"Coral Bay", 0x2A1B3D, 0xD9566B, 0xFFC38B},
    {L"Dune", 0x3B2416, 0xC98B4F, 0xF6DDA8},        {L"Evergreen", 0x0C1F17, 0x2E6B4A, 0xA7D49B},
    {L"First Light", 0x1B2440, 0x8C6BB1, 0xFFD1A6}, {L"Glacier", 0x0E2A3F, 0x4C9CC7, 0xE4F6FB},
    {L"Harbor", 0x111A2C, 0x35607F, 0xE0A458},      {L"Indigo", 0x0D0B26, 0x4338A8, 0xB9A8FF},
    {L"Lagoon", 0x06262D, 0x0F8B8D, 0xB8F2E6},      {L"Mars", 0x220A0A, 0xA63D2F, 0xF2A65A},
    {L"Midnight", 0x05070F, 0x1C2A4A, 0x8FA8D9},    {L"Orchid", 0x21102E, 0xA2417F, 0xF7B7D2},
    {L"Polar", 0x101826, 0x5B7C99, 0xE9EFF5},       {L"Rosewood", 0x1A0C12, 0x7D2E46, 0xE8A3A3},
    {L"Sundown", 0x1D1033, 0xE0563F, 0xFFD36E},     {L"Teal Hills", 0x071C1F, 0x2B7A78, 0xDEF2F1},
    {L"Violet Peak", 0x150C2B, 0x6C3FB4, 0xF0C6FF}, {L"Wheat", 0x2C2A1A, 0xA89B4B, 0xFBF3C4},
};
constexpr UINT kW = 3840, kH = 2160;
constexpr float kScale = kW / 1280.0f;   // the scenes are laid out on 1280x720

HRESULT draw(ID2D1Factory* d2d, ID2D1RenderTarget* rt, const Scene& s, unsigned seed) {
    std::mt19937 gen(seed);
    auto rnd = [&](float a, float b) { return a + (b - a) * float(gen() / 4294967296.0); };   // same on every machine
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<ID2D1GradientStopCollection> stops;
    ComPtr<ID2D1LinearGradientBrush> sky;
    D2D1_GRADIENT_STOP gs[] = {{0, D2D1::ColorF(s.dark)}, {0.55f, D2D1::ColorF(s.mid)}, {1, D2D1::ColorF(s.light)}};
    HRESULT hr;
    if (FAILED(hr = rt->CreateSolidColorBrush(D2D1::ColorF(s.light), &brush)) ||
        FAILED(hr = rt->CreateGradientStopCollection(gs, 3, &stops)) ||
        FAILED(hr = rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0, 0}, {0, 720}), stops.Get(), &sky)))
        return hr;

    rt->BeginDraw();
    rt->SetTransform(D2D1::Matrix3x2F::Scale(kScale, kScale));
    rt->FillRectangle({0, 0, 1280, 720}, sky.Get());

    // Sun with a soft halo
    float r = rnd(55, 95);
    D2D1_POINT_2F c{rnd(250, 900), rnd(170, 330)};
    for (int i = 3; i >= 0; --i) {
        brush->SetColor(D2D1::ColorF(s.light, i ? 0.11f : 0.92f));
        rt->FillEllipse({c, r + i * 22.5f, r + i * 22.5f}, brush.Get());
    }

    // Four layers of hills, darker towards the front
    for (int layer = 0; layer < 4; ++layer) {
        ComPtr<ID2D1PathGeometry> path;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(hr = d2d->CreatePathGeometry(&path)) || FAILED(hr = path->Open(&sink))) break;
        float f = rnd(0.003f, 0.007f), p1 = rnd(0, 6), p2 = rnd(0, 6), amp = 75.0f - 12 * layer;
        sink->BeginFigure({0, 720}, D2D1_FIGURE_BEGIN_FILLED);
        for (float x = 0; x <= 1280; x += 4)
            sink->AddLine({x, 380 + 85.0f * layer + amp * std::sin(x * f + p1) + 0.35f * amp * std::sin(x * f * 2.7f + p2)});
        sink->AddLine({1280, 720});
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (FAILED(hr = sink->Close())) break;
        brush->SetColor(D2D1::ColorF(s.dark, (95 + 50 * layer) / 255.0f));
        rt->FillGeometry(path.Get(), brush.Get());
    }
    HRESULT end = rt->EndDraw();
    return FAILED(hr) ? hr : end;
}

HRESULT save(IWICImagingFactory* wic, IWICBitmap* bmp, const std::wstring& file) {
    ComPtr<IWICBitmapSource> bgr;
    ComPtr<IWICStream> st;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> fr;
    ComPtr<IPropertyBag2> props;
    HRESULT hr;
    if (FAILED(hr = WICConvertBitmapSource(GUID_WICPixelFormat24bppBGR, bmp, &bgr)) || FAILED(hr = wic->CreateStream(&st)) ||
        FAILED(hr = st->InitializeFromFilename(file.c_str(), GENERIC_WRITE)) ||
        FAILED(hr = wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &enc)) ||
        FAILED(hr = enc->Initialize(st.Get(), WICBitmapEncoderNoCache)) || FAILED(hr = enc->CreateNewFrame(&fr, &props)))
        return hr;
    wchar_t quality[] = L"ImageQuality";
    PROPBAG2 opt{};
    opt.pstrName = quality;
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_R4;
    v.fltVal = 0.95f;
    props->Write(1, &opt, &v);
    if (FAILED(hr = fr->Initialize(props.Get())) || FAILED(hr = fr->WriteSource(bgr.Get(), nullptr)) || FAILED(hr = fr->Commit()))
        return hr;
    return enc->Commit();
}

} // namespace

void createStarterPictures(const std::wstring& dir, const std::atomic<bool>& stop) {
    CreateDirectoryW(dir.c_str(), nullptr);
    ComPtr<IWICImagingFactory> wic;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IWICBitmap> bmp;
    ComPtr<ID2D1RenderTarget> rt;
    unsigned seed = 100;
    for (auto& s : kScenes) {
        ++seed;
        std::wstring file = dir + L"\\" + s.name + L".jpg", tmp = file + L".tmp";
        if (stop) return;
        if (GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        double t = nowMs();
        HRESULT hr = S_OK;
        if (!rt) {
            auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                                                      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
            if (FAILED(hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
                FAILED(hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr,
                                              reinterpret_cast<void**>(d2d.GetAddressOf()))) ||
                FAILED(hr = wic->CreateBitmap(kW, kH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bmp)) ||
                FAILED(hr = d2d->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt))) {
                logf("starter pictures failed: 0x%08lx", static_cast<unsigned long>(hr));
                return;
            }
        }
        if (SUCCEEDED(hr = draw(d2d.Get(), rt.Get(), s, seed))) hr = save(wic.Get(), bmp.Get(), tmp);
        if (FAILED(hr) || !MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(tmp.c_str());
        logf("starter picture %ls 0x%08lx %.0f ms", s.name, static_cast<unsigned long>(hr), nowMs() - t);
    }
}
