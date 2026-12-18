#include "plume_d3d11_swapchain.h"

#include <algorithm>
#include <cstdio>

namespace plume {

bool D3D11NativeSwapChain::create(D3D11DeviceContext &deviceContext, HWND targetWindow,
                                  UINT bufferCount, DXGI_FORMAT bufferFormat,
                                  bool enableTearing) {
    if (!deviceContext.isValid() || !targetWindow || !IsWindow(targetWindow) ||
        bufferCount < 2 || bufferCount > 4)
        return false;

    context = &deviceContext;
    window = targetWindow;
    format = bufferFormat;
    swapChain.Reset();
    releaseBackBuffers();

    Microsoft::WRL::ComPtr<IDXGIFactory2> factory2;
    HRESULT hr = context->factory.As(&factory2);
    if (FAILED(hr)) {
        std::fprintf(stderr, "D3D11 DXGI IDXGIFactory2 query failed (HRESULT=0x%08lX).\n",
            static_cast<unsigned long>(hr));
        context = nullptr;
        window = nullptr;
        return false;
    }

    RECT rc = {};
    if (!GetClientRect(window, &rc)) {
        std::fprintf(stderr, "D3D11 DXGI GetClientRect failed (error=%lu).\n",
            static_cast<unsigned long>(GetLastError()));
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

    BOOL tearingSupported = FALSE;
    Microsoft::WRL::ComPtr<IDXGIFactory5> factory5;
    allowTearing = enableTearing &&
        SUCCEEDED(context->factory.As(&factory5)) &&
        SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                                                &tearingSupported, sizeof(tearingSupported))) &&
        tearingSupported;
    flags = allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    desc.Flags = flags;

    auto createWithFlags = [&](UINT creationFlags) -> HRESULT {
        desc.Flags = creationFlags;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        HRESULT result = factory2->CreateSwapChainForHwnd(
            context->device.Get(), window, &desc, nullptr, nullptr, &swapChain);
        if (FAILED(result)) {
            desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            result = factory2->CreateSwapChainForHwnd(
                context->device.Get(), window, &desc, nullptr, nullptr, &swapChain);
        }
        return result;
    };

    hr = createWithFlags(flags);
    if (FAILED(hr) && flags != 0) {
        // Tearing is optional. Retry both supported flip effects without it.
        flags = 0;
        allowTearing = false;
        hr = createWithFlags(0);
    }
    if (FAILED(hr)) {
        std::fprintf(stderr,
            "D3D11 DXGI CreateSwapChainForHwnd failed (HRESULT=0x%08lX, HWND=%p, "
            "client=%ux%u, buffers=%u, format=%u, flags=%u).\n",
            static_cast<unsigned long>(hr), static_cast<void *>(window),
            desc.Width, desc.Height, desc.BufferCount,
            static_cast<unsigned>(desc.Format), flags);
        context = nullptr;
        window = nullptr;
        return false;
    }

    factory2->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
    syncInterval = 1;

    // CreateSwapChainForHwnd already creates the buffers. Calling ResizeBuffers
    // here is unnecessary and can invalidate or obscure the initial GetBuffer
    // failure. Fetch the original buffers directly.
    if (!acquireBackBuffers()) {
        const bool retryWithoutTearing = flags != 0;
        releaseBackBuffers();
        swapChain.Reset();
        if (retryWithoutTearing) {
            flags = 0;
            allowTearing = false;
            hr = createWithFlags(0);
            if (SUCCEEDED(hr)) {
                factory2->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
                if (acquireBackBuffers())
                    return true;
                releaseBackBuffers();
                swapChain.Reset();
            }
            std::fprintf(stderr,
                "D3D11 DXGI no-tearing retry failed (HRESULT=0x%08lX).\n",
                static_cast<unsigned long>(hr));
        }
        context = nullptr;
        window = nullptr;
        return false;
    }
    return true;
}

bool D3D11NativeSwapChain::acquireBackBuffers() {
    if (!swapChain || !context || !context->device) return false;

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    HRESULT hr = swapChain->GetDesc1(&desc);
    if (FAILED(hr)) {
        std::fprintf(stderr, "D3D11 DXGI GetDesc1 failed (HRESULT=0x%08lX).\n",
            static_cast<unsigned long>(hr));
        return false;
    }
    std::fprintf(stderr,
        "D3D11 DXGI swapchain buffers=%u size=%ux%u format=%u effect=%u flags=%u\n",
        desc.BufferCount, desc.Width, desc.Height,
        static_cast<unsigned>(desc.Format), static_cast<unsigned>(desc.SwapEffect),
        desc.Flags);

    backBuffers.resize(desc.BufferCount);
    for (UINT i = 0; i < desc.BufferCount; ++i) {
        hr = swapChain->GetBuffer(i, IID_PPV_ARGS(&backBuffers[i].texture));
        if (FAILED(hr)) {
            std::fprintf(stderr,
                "D3D11 DXGI GetBuffer(%u/%u) failed (HRESULT=0x%08lX).\n",
                i, desc.BufferCount, static_cast<unsigned long>(hr));
            releaseBackBuffers();
            return false;
        }
        hr = context->device->CreateRenderTargetView(backBuffers[i].texture.Get(),
            nullptr, &backBuffers[i].renderTargetView);
        if (FAILED(hr)) {
            std::fprintf(stderr,
                "D3D11 DXGI CreateRenderTargetView(%u) failed (HRESULT=0x%08lX).\n",
                i, static_cast<unsigned long>(hr));
            releaseBackBuffers();
            return false;
        }
    }

    Microsoft::WRL::ComPtr<IDXGISwapChain3> chain3;
    currentBufferIndex = SUCCEEDED(swapChain.As(&chain3))
        ? chain3->GetCurrentBackBufferIndex() : 0;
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
    context->immediateContext->ClearState();
    context->immediateContext->Flush();

    const HRESULT hr = swapChain->ResizeBuffers(0, width, height, format, flags);
    if (FAILED(hr)) {
        std::fprintf(stderr,
            "D3D11 DXGI ResizeBuffers(%u,%u) failed (HRESULT=0x%08lX).\\n",
            width, height, static_cast<unsigned long>(hr));
        return false;
    }
    return acquireBackBuffers();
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

namespace plume {
namespace {

DXGI_FORMAT swapChainFormat(RenderFormat format) {
    switch (format) {
    case RenderFormat::R8G8B8A8_UNORM: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case RenderFormat::B8G8R8A8_UNORM: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case RenderFormat::UNKNOWN: return DXGI_FORMAT_B8G8R8A8_UNORM;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}

} // namespace

D3D11RenderSwapChain::D3D11RenderSwapChain(
    D3D11DeviceContext *deviceContext, const RenderSwapChainDesc &desc)
    : context(deviceContext), renderWindow(desc.renderWindow), renderFormat(desc.format) {
    if (!context || !context->isValid() || !renderWindow) {
        error = "D3D11 RenderSwapChain requires a valid device and HWND.";
        return;
    }

    const DXGI_FORMAT format = swapChainFormat(renderFormat);
    if (format == DXGI_FORMAT_UNKNOWN) {
        error = "Requested RenderSwapChain format is not supported by D3D11.";
        return;
    }
    if (renderFormat == RenderFormat::UNKNOWN)
        renderFormat = RenderFormat::B8G8R8A8_UNORM;

    const UINT bufferCount = desc.textureCount == 0 ? 2U : desc.textureCount;
    if (bufferCount < 2 || bufferCount > 4) {
        error = "D3D11 RenderSwapChain requires between two and four backbuffers.";
        return;
    }
    if (!completion.create(context->device.Get())) {
        error = "Failed to create D3D11 swapchain completion query.";
        return;
    }
    if (!native.create(*context, renderWindow, bufferCount, format, true)) {
        error = "Failed to create native DXGI swapchain.";
        return;
    }
    if (!rebuildBackbufferTextures()) {
        native.releaseBackBuffers();
        error = "Failed to expose DXGI backbuffers as Plume textures.";
        return;
    }
    valid = true;
}

bool D3D11RenderSwapChain::rebuildBackbufferTextures() {
    if (!context || native.backBuffers.empty()) return false;
    textures.clear();
    textures.reserve(native.backBuffers.size());
    for (const auto &backbuffer : native.backBuffers) {
        if (!backbuffer.texture) {
            textures.clear();
            return false;
        }
        auto texture = std::make_unique<D3D11Texture>(
            context, backbuffer.texture.Get(), renderFormat);
        if (!texture->valid) {
            error = texture->error;
            textures.clear();
            return false;
        }
        textures.emplace_back(std::move(texture));
    }
    return true;
}

bool D3D11RenderSwapChain::present(
    uint32_t textureIndex, RenderCommandSemaphore **waitSemaphores,
    uint32_t waitSemaphoreCount) {
    if (!valid || textureIndex >= textures.size() ||
        textureIndex != native.getCurrentBufferIndex() ||
        (waitSemaphoreCount && !waitSemaphores)) {
        return false;
    }

    std::lock_guard<std::mutex> lock(context->immediateContextMutex);
    for (uint32_t i = 0; i < waitSemaphoreCount; ++i) {
        auto *sync = dynamic_cast<D3D11EventSync *>(waitSemaphores[i]);
        if (!sync || !sync->wait(context->immediateContext.Get()))
            return false;
    }
    return native.present();
}

void D3D11RenderSwapChain::wait() {
    if (!valid || !context || !context->immediateContext) return;
    std::lock_guard<std::mutex> lock(context->immediateContextMutex);
    D3D11EventSync fence;
    if (fence.create(context->device.Get()) &&
        fence.signal(context->immediateContext.Get())) {
        fence.wait(context->immediateContext.Get());
    }
}

bool D3D11RenderSwapChain::resize() {
    if (!valid || !context) return false;
    RECT rect = {};
    if (!GetClientRect(native.window, &rect)) return false;
    const UINT width = static_cast<UINT>(std::max<LONG>(0, rect.right - rect.left));
    const UINT height = static_cast<UINT>(std::max<LONG>(0, rect.bottom - rect.top));
    if (!width || !height) return false;

    wait();
    std::lock_guard<std::mutex> lock(context->immediateContextMutex);
    textures.clear();
    if (!native.resize(width, height) || !rebuildBackbufferTextures()) {
        valid = false;
        error = "DXGI swapchain resize or backbuffer recreation failed.";
        return false;
    }
    return true;
}

bool D3D11RenderSwapChain::needsResize() const {
    if (!valid || !native.swapChain || !native.window) return false;
    RECT rect = {};
    if (!GetClientRect(native.window, &rect)) return false;
    const UINT width = static_cast<UINT>(std::max<LONG>(0, rect.right - rect.left));
    const UINT height = static_cast<UINT>(std::max<LONG>(0, rect.bottom - rect.top));
    return width != native.getWidth() || height != native.getHeight();
}

void D3D11RenderSwapChain::setVsyncEnabled(bool enabled) {
    native.setVsyncEnabled(enabled);
}

bool D3D11RenderSwapChain::isVsyncEnabled() const {
    return native.isVsyncEnabled();
}

uint32_t D3D11RenderSwapChain::getWidth() const {
    return native.getWidth();
}

uint32_t D3D11RenderSwapChain::getHeight() const {
    return native.getHeight();
}

RenderTexture *D3D11RenderSwapChain::getTexture(uint32_t textureIndex) {
    return textureIndex < textures.size() ? textures[textureIndex].get() : nullptr;
}

uint32_t D3D11RenderSwapChain::getTextureCount() const {
    return static_cast<uint32_t>(textures.size());
}

bool D3D11RenderSwapChain::acquireTexture(
    RenderCommandSemaphore *signalSemaphore, uint32_t *textureIndex) {
    if (!valid || !textureIndex || textures.empty()) return false;
    if (needsResize() && !resize()) return false;

    const UINT index = native.getCurrentBufferIndex();
    if (index >= textures.size()) return false;

    if (signalSemaphore) {
        auto *sync = dynamic_cast<D3D11EventSync *>(signalSemaphore);
        if (!sync) return false;
        // Event queries are issued on the immediate context. Serialize this
        // signal/wait pair with queue submission, presentation, and other
        // swapchain operations using the same device context.
        std::lock_guard<std::mutex> lock(context->immediateContextMutex);
        if (sync->isSubmitted() && !sync->wait(context->immediateContext.Get()))
            return false;
        if (!sync->signal(context->immediateContext.Get())) return false;
    }

    *textureIndex = index;
    return true;
}

RenderWindow D3D11RenderSwapChain::getWindow() const {
    return renderWindow;
}

bool D3D11RenderSwapChain::isEmpty() const {
    return !valid || textures.empty() || !getWidth() || !getHeight();
}

} // namespace plume
