// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#pragma once

#include "plume_d3d11_device.h"
#include "plume_d3d11_resources.h"
#include "plume_d3d11_sync.h"
#include "plume_render_interface.h"

#include <vector>

#include <windows.h>
#include <dxgi1_2.h>

namespace plume {

// Native DXGI swapchain primitive. It intentionally does not inherit
// RenderSwapChain until the D3D11 command queue/fence semantics are implemented.
struct D3D11NativeSwapChain {
    struct BackBuffer {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> renderTargetView;
    };

    D3D11DeviceContext *context = nullptr;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain;
    std::vector<BackBuffer> backBuffers;
    HWND window = nullptr;
    DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM;
    UINT flags = 0;
    UINT syncInterval = 1;
    UINT currentBufferIndex = 0;
    bool allowTearing = false;

    D3D11NativeSwapChain() = default;
    D3D11NativeSwapChain(const D3D11NativeSwapChain &) = delete;
    D3D11NativeSwapChain &operator=(const D3D11NativeSwapChain &) = delete;

    bool create(D3D11DeviceContext &deviceContext, HWND targetWindow,
                UINT bufferCount = 2,
                DXGI_FORMAT bufferFormat = DXGI_FORMAT_B8G8R8A8_UNORM,
                bool enableTearing = false);
    bool present();
    void setVsyncEnabled(bool enabled) noexcept;
    bool isVsyncEnabled() const noexcept;
    bool resize();
    bool resize(UINT width, UINT height);
    void releaseBackBuffers() noexcept;
    ID3D11RenderTargetView *getCurrentRenderTargetView() const noexcept;
    UINT getCurrentBufferIndex() const noexcept;
    UINT getBufferCount() const noexcept;
    UINT getWidth() const noexcept;
    UINT getHeight() const noexcept;
    bool isValid() const noexcept;

};

// RHI wrapper around the native DXGI swapchain. Backbuffers are exposed as
// RenderTexture instances and all waits are serialized on the D3D11 immediate
// context because D3D11 does not provide GPU queue semaphores.
struct D3D11RenderSwapChain final : RenderSwapChain {
    D3D11DeviceContext *context = nullptr;
    D3D11NativeSwapChain native;
    std::vector<std::unique_ptr<D3D11Texture>> textures;
    D3D11EventSync completion;
    RenderWindow renderWindow = nullptr;
    RenderFormat renderFormat = RenderFormat::UNKNOWN;
    bool valid = false;
    std::string error;

    D3D11RenderSwapChain(D3D11DeviceContext *context, const RenderSwapChainDesc &desc);
    bool rebuildBackbufferTextures();

    bool present(uint32_t textureIndex, RenderCommandSemaphore **waitSemaphores,
                 uint32_t waitSemaphoreCount) override;
    void wait() override;
    bool resize() override;
    bool needsResize() const override;
    void setVsyncEnabled(bool enabled) override;
    bool isVsyncEnabled() const override;
    uint32_t getWidth() const override;
    uint32_t getHeight() const override;
    RenderTexture *getTexture(uint32_t textureIndex) override;
    uint32_t getTextureCount() const override;
    bool acquireTexture(RenderCommandSemaphore *signalSemaphore,
                        uint32_t *textureIndex) override;
    RenderWindow getWindow() const override;
    bool isEmpty() const override;
    uint32_t getRefreshRate() const override { return 0; }
};

} // namespace plume
