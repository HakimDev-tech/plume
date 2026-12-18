// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#include "plume_d3d11_device.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <vector>

namespace plume {
namespace {

std::string toUtf8(const wchar_t *text) {
    if (!text || !*text) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (length <= 1) return {};
    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), length, nullptr, nullptr);
    result.pop_back();
    return result;
}

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

void setError(std::string *out, const std::string &message) {
    if (out) *out = message;
}

} // namespace

bool D3D11DeviceContext::isValid() const noexcept {
    return factory && device && immediateContext;
}

bool D3D11DeviceContext::create(D3D11DeviceContext &result,
                                const std::string &preferredDeviceName,
                                bool allowWarp,
                                std::string *errorMessage) {
    result.immediateContext.Reset();
    result.device.Reset();
    result.adapter.Reset();
    result.factory.Reset();
    result.featureLevel = D3D_FEATURE_LEVEL_9_1;
    result.adapterDescription = {};
    setError(errorMessage, {});

    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&result.factory));
    if (FAILED(hr)) {
        setError(errorMessage, "CreateDXGIFactory1 failed (HRESULT=" + std::to_string(static_cast<unsigned long>(hr)) + ")");
        return false;
    }

    std::vector<Microsoft::WRL::ComPtr<IDXGIAdapter1>> adapters;
    for (UINT index = 0;; ++index) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> candidate;
        hr = result.factory->EnumAdapters1(index, &candidate);
        if (hr == DXGI_ERROR_NOT_FOUND) break;
        if (FAILED(hr)) {
            setError(errorMessage, "IDXGIFactory1::EnumAdapters1 failed (HRESULT=" + std::to_string(static_cast<unsigned long>(hr)) + ")");
            return false;
        }

        DXGI_ADAPTER_DESC1 desc = {};
        if (FAILED(candidate->GetDesc1(&desc))) continue;
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        adapters.push_back(std::move(candidate));
    }

    const std::string wanted = lower(preferredDeviceName);
    auto selected = adapters.end();
    if (!wanted.empty()) {
        selected = std::find_if(adapters.begin(), adapters.end(), [&](const auto &candidate) {
            DXGI_ADAPTER_DESC1 desc = {};
            if (FAILED(candidate->GetDesc1(&desc))) return false;
            return lower(toUtf8(desc.Description)).find(wanted) != std::string::npos;
        });
        if (selected == adapters.end()) {
            setError(errorMessage, "No hardware DXGI adapter matched: " + preferredDeviceName);
            return false;
        }
    }

    // Runtime shaders are compiled as shader model 5.0 DXBC, which requires
    // D3D feature level 11_0. Do not create a lower-level device that would
    // initialize successfully but fail later when the game's shaders load.
    constexpr std::array<D3D_FEATURE_LEVEL, 2> levels = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0
    };

    auto tryCreate = [&](IDXGIAdapter1 *adapter) -> HRESULT {
        result.device.Reset();
        result.immediateContext.Reset();
        result.featureLevel = D3D_FEATURE_LEVEL_9_1;
        const D3D_DRIVER_TYPE driverType = adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE;
        HRESULT createResult = D3D11CreateDevice(adapter, driverType, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels.data(), static_cast<UINT>(levels.size()), D3D11_SDK_VERSION,
            &result.device, &result.featureLevel, &result.immediateContext);
        if (createResult == E_INVALIDARG) {
            result.device.Reset();
            result.immediateContext.Reset();
            createResult = D3D11CreateDevice(adapter, driverType, nullptr, 0,
                levels.data() + 1, static_cast<UINT>(levels.size() - 1), D3D11_SDK_VERSION,
                &result.device, &result.featureLevel, &result.immediateContext);
        }
        return createResult;
    };

    if (selected != adapters.end()) {
        result.adapter = *selected;
        hr = tryCreate(result.adapter.Get());
    } else {
        hr = E_FAIL;
        for (auto &candidate : adapters) {
            hr = tryCreate(candidate.Get());
            if (SUCCEEDED(hr)) {
                result.adapter = candidate;
                break;
            }
        }
    }

    if (FAILED(hr) && allowWarp) {
        result.adapter.Reset();
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels.data(), static_cast<UINT>(levels.size()), D3D11_SDK_VERSION,
            &result.device, &result.featureLevel, &result.immediateContext);
        if (hr == E_INVALIDARG) {
            result.device.Reset();
            result.immediateContext.Reset();
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
                levels.data() + 1, static_cast<UINT>(levels.size() - 1), D3D11_SDK_VERSION,
                &result.device, &result.featureLevel, &result.immediateContext);
        }
    }

    if (FAILED(hr) || !result.device || !result.immediateContext) {
        result.device.Reset();
        result.immediateContext.Reset();
        setError(errorMessage, "D3D11CreateDevice failed (HRESULT=" + std::to_string(static_cast<unsigned long>(hr)) + ")");
        return false;
    }

    if (result.featureLevel < D3D_FEATURE_LEVEL_11_0) {
        result.device.Reset();
        result.immediateContext.Reset();
        result.adapter.Reset();
        setError(errorMessage, "D3D11 backend requires feature level 11_0 for shader model 5.0 DXBC.");
        return false;
    }

    if (result.adapter) {
        hr = result.adapter->GetDesc1(&result.adapterDescription);
        if (FAILED(hr)) {
            setError(errorMessage, "IDXGIAdapter1::GetDesc1 failed after device creation");
            result.device.Reset();
            result.immediateContext.Reset();
            result.adapter.Reset();
            return false;
        }
    } else {
        result.adapterDescription.Description[0] = L'W';
        result.adapterDescription.Description[1] = L'A';
        result.adapterDescription.Description[2] = L'R';
        result.adapterDescription.Description[3] = L'P';
    }

    return result.isValid() || (allowWarp && result.device && result.immediateContext);
}

} // namespace plume
