#include "gfx.h"

static constexpr UINT kSwapFlags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

bool Gfx::create(HWND hwnd, int w, int h, bool hardware) {
    release();
    if (FAILED(D3D11CreateDevice(nullptr, hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, nullptr,
                                 D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_SINGLETHREADED, nullptr, 0,
                                 D3D11_SDK_VERSION, &d3d_, nullptr, &ctx_)))
        return false;
    ComPtr<IDXGIDevice1> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(d3d_.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetParent(IID_PPV_ARGS(&factory))))
        return false;

    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Width = w;
    d.Height = h;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 2;
    d.Scaling = DXGI_SCALING_STRETCH;   // required for composition
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    d.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    d.Flags = kSwapFlags;
    ComPtr<IDXGISwapChain1> sc;
    if (FAILED(factory->CreateSwapChainForComposition(d3d_.Get(), &d, nullptr, &sc)) || FAILED(sc.As(&swap_)))
        return false;
    if (FAILED(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&comp_))) ||
        FAILED(comp_->CreateTargetForHwnd(hwnd, TRUE, &target_)) || FAILED(comp_->CreateVisual(&visual_)) ||
        FAILED(visual_->SetContent(swap_.Get())) || FAILED(target_->SetRoot(visual_.Get())) || FAILED(comp_->Commit()))
        return false;
    swap_->SetMaximumFrameLatency(1);
    waitable_ = swap_->GetFrameLatencyWaitableObject();

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf())) ||
        FAILED(factory_->CreateDevice(dxgi.Get(), &d2d_)) ||
        FAILED(d2d_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_)))
        return false;
    dc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return bindTarget();
}

void Gfx::release() {
    dc_.Reset();
    d2d_.Reset();
    factory_.Reset();
    if (waitable_) CloseHandle(waitable_);
    waitable_ = nullptr;
    visual_.Reset();
    target_.Reset();
    comp_.Reset();
    swap_.Reset();
    if (ctx_) {
        ctx_->ClearState();
        ctx_->Flush();
    }
    ctx_.Reset();
    d3d_.Reset();
}

bool Gfx::bindTarget() {
    ComPtr<IDXGISurface> surf;
    ComPtr<ID2D1Bitmap1> bmp;
    D2D1_BITMAP_PROPERTIES1 p{};
    p.pixelFormat = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
    p.dpiX = p.dpiY = 96;   // drawing happens directly in pixels
    p.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    if (FAILED(swap_->GetBuffer(0, IID_PPV_ARGS(&surf))) || FAILED(dc_->CreateBitmapFromDxgiSurface(surf.Get(), &p, &bmp)))
        return false;
    dc_->SetTarget(bmp.Get());
    return true;
}

bool Gfx::resize(int w, int h) {
    dc_->SetTarget(nullptr);
    ctx_->ClearState();
    ctx_->Flush();
    return SUCCEEDED(swap_->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, kSwapFlags)) && bindTarget();
}

bool Gfx::present(UINT syncInterval) {
    HRESULT hr = swap_->Present(syncInterval, 0);
    return SUCCEEDED(hr);
}

void Gfx::trim() {
    d2d_->ClearResources(0);
    ComPtr<IDXGIDevice3> dev;
    if (SUCCEEDED(d3d_.As(&dev))) {
        ctx_->ClearState();
        dev->Trim();
    }
}
