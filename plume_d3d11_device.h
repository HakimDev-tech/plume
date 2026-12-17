// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#pragma once

#include <mutex>
#include <string>

#include <d3d11.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

namespace plume {

// Owns the native D3D11 device bootstrap objects. This is deliberately a
// low-level building block; it is not yet a RenderDevice implementation.
struct D3D11DeviceContext {
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> immediateContext;
    // All immediate-context calls across logical DIRECT/COPY queues are serialized here.
    std::mutex immediateContextMutex;
    D3D_FEATURE_LEVEL featureLevel = D3D_FEATURE_LEVEL_9_1;
    DXGI_ADAPTER_DESC1 adapterDescription = {};

    D3D11DeviceContext() = default;
    D3D11DeviceContext(const D3D11DeviceContext &) = delete;
    D3D11DeviceContext &operator=(const D3D11DeviceContext &) = delete;

    // preferredDeviceName is matched against the DXGI adapter description.
    // An empty name selects the first suitable hardware adapter.
    static bool create(D3D11DeviceContext &result,
                       const std::string &preferredDeviceName = {},
                       bool allowWarp = false,
                       std::string *errorMessage = nullptr);

    bool isValid() const noexcept;
};

} // namespace plume
