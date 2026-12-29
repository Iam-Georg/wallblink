// Direct3D/Direct2D device and swap chain of a window.
#pragma once
#include "util.h"
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_3.h>

class Gfx {
public:
    ~Gfx() { release(); }
    bool create(HWND hwnd, int w, int h, bool hardware);
    void release();
    bool resize(int w, int h);
    // false = device lost, must be recreated.
    bool present(UINT syncInterval);
    void trim();

    ID2D1DeviceContext* dc() const { return dc_.Get(); }
    ID2D1Factory1* factory() const { return factory_.Get(); }
    HANDLE frameWaitable() const { return waitable_; }
    explicit operator bool() const { return dc_ != nullptr; }

private:
    bool bindTarget();
    ComPtr<ID3D11Device> d3d_;
    ComPtr<ID3D11DeviceContext> ctx_;
    ComPtr<IDXGISwapChain2> swap_;
    ComPtr<IDCompositionDevice> comp_;      // presents the swap chain with an alpha channel
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual> visual_;
    ComPtr<ID2D1Factory1> factory_;
    ComPtr<ID2D1Device> d2d_;
    ComPtr<ID2D1DeviceContext> dc_;
    HANDLE waitable_ = nullptr;
};
