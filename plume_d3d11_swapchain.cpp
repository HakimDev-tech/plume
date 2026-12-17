#include "plume_d3d11_swapchain.h"

#include <algorithm>

namespace plume {

bool D3D11NativeSwapChain::create(D3D11DeviceContext &deviceContext, HWND targetWindow,
                                  UINT bufferCount, DXGI_FORMAT bufferFormat,
                                  bool enableTearing) {
    if (!deviceContext.isValid() || !targetWindow || bufferCount < 2 || bufferCount > 4)
        return false;
    context = &deviceContext;
    window = targetWindow;
    format = bufferFormat;
    swapChain.Reset();
    releaseBackBuffers();

    Microsoft::WRL::ComPtr<IDXGIFactory2> factory2;
    if (FAILED(context->factory.As(&factory2))) {
        context = nullptr;
        window = nullptr;
        return false;
    }

    BOOL tearing = FALSE;
    Microsoft::WRL::ComPtr<IDXGIFactory5> factory5;
    allowTearing = enableTearing &&
        SUCCEEDED(context->factory.As(&factory5)) &&
        SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                                                &tearing, sizeof(tearing))) && tearing;
    flags = allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

    RECT rc = {};
    if (!GetClientRect(window, &rc)) {
        context = nullptr;
        window = nullptr;
        return false;
    }
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
    desc.Height = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = bufferCount;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    desc.Flags = flags;

    HRESULT hr = factory2->CreateSwapChainForHwnd(context->device.Get(), window,
                                                   &desc, nullptr, nullptr, &swapChain);
    if (FAILED(hr)) {
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        hr = factory2->CreateSwapChainForHwnd(context->device.Get(), window,
                                               &desc, nullptr, nullptr, &swapChain);
    }
    if (FAILED(hr)) {
        context = nullptr;
        window = nullptr;
        return false;
    }
    factory2->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
    syncInterval = 1;
    if (!resize(desc.Width, desc.Height)) {
        releaseBackBuffers();
        swapChain.Reset();
        context = nullptr;
        window = nullptr;
        return false;
    }
    return true;
}

void D3D11NativeSwapChain::setVsyncEnabled(bool enabled) noexcept {
    syncInterval = enabled ? 1U : 0U;
}

bool D3D11NativeSwapChain::isVsyncEnabled() const noexcept {
    return syncInterval != 0;
}

bool D3D11NativeSwapChain::present() {
    if (!isValid()) return false;
    const UINT presentFlags = allowTearing && syncInterval == 0 ? DXGI_PRESENT_ALLOW_TEARING : 0;
    if (FAILED(swapChain->Present(syncInterval, presentFlags))) return false;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> chain3;
    currentBufferIndex = SUCCEEDED(swapChain.As(&chain3))
        ? chain3->GetCurrentBackBufferIndex()
        : (currentBufferIndex + 1) % static_cast<UINT>(backBuffers.size());
    return true;
}

bool D3D11NativeSwapChain::resize() {
    if (!isValid()) return false;
    RECT rc = {};
    if (!GetClientRect(window, &rc)) return false;
    return resize(static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left)),
                  static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top)));
}

bool D3D11NativeSwapChain::resize(UINT width, UINT height) {
    if (!swapChain || !context || !width || !height) return false;
    releaseBackBuffers();
    context->immediateContext->OMSetRenderTargets(0, nullptr, nullptr);
    context->immediateContext->Flush();
    if (FAILED(swapChain->ResizeBuffers(0, width, height, format, flags))) return false;

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    if (FAILED(swapChain->GetDesc1(&desc))) return false;
    backBuffers.resize(desc.BufferCount);
    for (UINT i = 0; i < desc.BufferCount; ++i) {
        if (FAILED(swapChain->GetBuffer(i, IID_PPV_ARGS(&backBuffers[i].texture))) ||
            FAILED(context->device->CreateRenderTargetView(backBuffers[i].texture.Get(),
                nullptr, &backBuffers[i].renderTargetView))) {
            releaseBackBuffers();
            return false;
        }
    }
    Microsoft::WRL::ComPtr<IDXGISwapChain3> chain3;
    currentBufferIndex = SUCCEEDED(swapChain.As(&chain3))
        ? chain3->GetCurrentBackBufferIndex() : 0;
    return true;
}

void D3D11NativeSwapChain::releaseBackBuffers() noexcept {
    backBuffers.clear();
    currentBufferIndex = 0;
}

ID3D11RenderTargetView *D3D11NativeSwapChain::getCurrentRenderTargetView() const noexcept {
    return currentBufferIndex < backBuffers.size()
        ? backBuffers[currentBufferIndex].renderTargetView.Get() : nullptr;
}

UINT D3D11NativeSwapChain::getCurrentBufferIndex() const noexcept { return currentBufferIndex; }
UINT D3D11NativeSwapChain::getBufferCount() const noexcept { return static_cast<UINT>(backBuffers.size()); }

UINT D3D11NativeSwapChain::getWidth() const noexcept {
    if (backBuffers.empty() || !backBuffers[0].texture) return 0;
    D3D11_TEXTURE2D_DESC d = {};
    backBuffers[0].texture->GetDesc(&d);
    return d.Width;
}

UINT D3D11NativeSwapChain::getHeight() const noexcept {
    if (backBuffers.empty() || !backBuffers[0].texture) return 0;
    D3D11_TEXTURE2D_DESC d = {};
    backBuffers[0].texture->GetDesc(&d);
    return d.Height;
}

bool D3D11NativeSwapChain::isValid() const noexcept {
    return context && context->isValid() && window && swapChain && !backBuffers.empty();
}

} // namespace plume
