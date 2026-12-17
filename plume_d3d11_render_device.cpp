// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#include "plume_d3d11_render_device.h"

#include <cstdio>

namespace plume {
namespace {

void diagnostic(const char *message) {
    OutputDebugStringA(message);
    OutputDebugStringA("\n");
}

std::string adapterName(const wchar_t *wide) {
    if (!wide || !*wide) return "Unknown D3D11 adapter";
    const int count = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (count <= 1) return "Unknown D3D11 adapter";
    std::string result(static_cast<size_t>(count), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, result.data(), count, nullptr, nullptr);
    result.pop_back();
    return result;
}

DXGI_FORMAT sampleFormat(RenderFormat format) {
    switch (format) {
    case RenderFormat::D16_UNORM: return DXGI_FORMAT_D16_UNORM;
    case RenderFormat::D32_FLOAT: return DXGI_FORMAT_D32_FLOAT;
    case RenderFormat::D32_FLOAT_S8_UINT: return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    default: return D3D11ToDXGIFormat(format);
    }
}

} // namespace

D3D11RenderDevice::D3D11RenderDevice(const std::string &preferredDeviceName,
                                     bool allowWarp) {
    if (!D3D11DeviceContext::create(context, preferredDeviceName, allowWarp, &error)) {
        diagnostic(("Plume D3D11 device creation failed: " + error).c_str());
        return;
    }

    description.name = adapterName(context.adapterDescription.Description);
    description.vendor = static_cast<RenderDeviceVendor>(context.adapterDescription.VendorId);
    description.dedicatedVideoMemory = context.adapterDescription.DedicatedVideoMemory;
    description.type = context.adapter
        ? (context.adapterDescription.DedicatedVideoMemory
            ? RenderDeviceType::DISCRETE : RenderDeviceType::INTEGRATED)
        : RenderDeviceType::CPU;

    capabilities.geometryShader =
        context.featureLevel >= D3D_FEATURE_LEVEL_10_0;
    // Resource arrays are virtualized through the game's 16-entry per-draw
    // SharedConstants tables. This is descriptor indexing emulation, not an
    // unbounded native D3D11 descriptor heap.
    capabilities.descriptorIndexing = true;
    capabilities.samplerMirrorClampToEdge = true;
    capabilities.queryPools = true;
    capabilities.maxTextureSize =
        context.featureLevel >= D3D_FEATURE_LEVEL_11_0 ? D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION :
        context.featureLevel >= D3D_FEATURE_LEVEL_10_0 ? 8192u : 4096u;
    valid = true;
}

std::unique_ptr<RenderDescriptorSet> D3D11RenderDevice::createDescriptorSet(
    const RenderDescriptorSetDesc &desc) {
    if (!valid) return nullptr;
    auto result = std::make_unique<D3D11DescriptorSet>(&context, desc);
    return result->valid ? std::move(result) : nullptr;
}

std::unique_ptr<RenderShader> D3D11RenderDevice::createShader(
    const void *data, uint64_t size, const char *entryPointName,
    RenderShaderFormat format) {
    if (!valid) return nullptr;
    auto result = std::make_unique<D3D11Shader>(data, size, entryPointName, format);
    return result->valid ? std::move(result) : nullptr;
}

std::unique_ptr<RenderSampler> D3D11RenderDevice::createSampler(
    const RenderSamplerDesc &desc) {
    if (!valid) return nullptr;
    auto result = std::make_unique<D3D11Sampler>(&context, desc);
    return result->valid ? std::move(result) : nullptr;
}

std::unique_ptr<RenderPipeline> D3D11RenderDevice::createComputePipeline(
    const RenderComputePipelineDesc &) {
    diagnostic("Plume D3D11: compute pipelines are not implemented.");
    return nullptr;
}

std::unique_ptr<RenderPipeline> D3D11RenderDevice::createGraphicsPipeline(
    const RenderGraphicsPipelineDesc &desc) {
    if (!valid) return nullptr;
    auto result = std::make_unique<D3D11GraphicsPipeline>(&context, desc);
    if (!result->valid) {
        diagnostic(("Plume D3D11 graphics pipeline creation failed: " + result->error).c_str());
        return nullptr;
    }
    return result;
}

std::unique_ptr<RenderPipeline> D3D11RenderDevice::createRaytracingPipeline(
    const RenderRaytracingPipelineDesc &, const RenderPipeline *) {
    diagnostic("Plume D3D11: ray-tracing pipelines are not supported.");
    return nullptr;
}

std::unique_ptr<RenderCommandQueue> D3D11RenderDevice::createCommandQueue(
    RenderCommandListType type) {
    if (!valid) return nullptr;
    auto result = std::make_unique<D3D11CommandQueue>(&context, type);
    return result->isValid() ? std::move(result) : nullptr;
}

std::unique_ptr<RenderBuffer> D3D11RenderDevice::createBuffer(
    const RenderBufferDesc &desc) {
    if (!valid) return nullptr;
    auto result = std::make_unique<D3D11Buffer>(&context, desc);
    if (!result->valid) {
        diagnostic(("Plume D3D11 buffer creation failed: " + result->error).c_str());
        return nullptr;
    }
    return result;
}

std::unique_ptr<RenderTexture> D3D11RenderDevice::createTexture(
    const RenderTextureDesc &desc) {
    if (!valid) return nullptr;
    auto result = std::make_unique<D3D11Texture>(&context, desc);
    if (!result->valid) {
        diagnostic(("Plume D3D11 texture creation failed: " + result->error).c_str());
        return nullptr;
    }
    return result;
}

std::unique_ptr<RenderAccelerationStructure>
D3D11RenderDevice::createAccelerationStructure(const RenderAccelerationStructureDesc &) {
    diagnostic("Plume D3D11: acceleration structures are not supported.");
    return nullptr;
}

std::unique_ptr<RenderPool> D3D11RenderDevice::createPool(const RenderPoolDesc &) {
    diagnostic("Plume D3D11: custom resource pools are not implemented.");
    return nullptr;
}

std::unique_ptr<RenderPipelineLayout> D3D11RenderDevice::createPipelineLayout(
    const RenderPipelineLayoutDesc &desc) {
    if (!valid) return nullptr;
    auto result = std::make_unique<D3D11PipelineLayout>(desc);
    if (!result->valid) {
        diagnostic(("Plume D3D11 pipeline-layout creation failed: " + result->error).c_str());
        return nullptr;
    }
    return result;
}

std::unique_ptr<RenderCommandFence> D3D11RenderDevice::createCommandFence() {
    if (!valid) return nullptr;
    auto result = std::make_unique<D3D11EventSync>();
    return result->create(context.device.Get()) ? std::move(result) : nullptr;
}

std::unique_ptr<RenderCommandSemaphore> D3D11RenderDevice::createCommandSemaphore() {
    if (!valid) return nullptr;
    auto result = std::make_unique<D3D11EventSync>();
    return result->create(context.device.Get()) ? std::move(result) : nullptr;
}

std::unique_ptr<RenderFramebuffer> D3D11RenderDevice::createFramebuffer(
    const RenderFramebufferDesc &desc) {
    if (!valid) return nullptr;
    auto result = std::make_unique<D3D11Framebuffer>(&context, desc);
    if (!result->valid) {
        diagnostic(("Plume D3D11 framebuffer creation failed: " + result->error).c_str());
        return nullptr;
    }
    return result;
}

std::unique_ptr<RenderQueryPool> D3D11RenderDevice::createQueryPool(uint32_t queryCount) {
    if (!valid || !queryCount) return nullptr;
    auto result = std::make_unique<D3D11TimestampQueryPool>();
    if (!result->create(&context, queryCount)) {
        diagnostic("Plume D3D11: timestamp query-pool creation failed.");
        return nullptr;
    }
    return result;
}

void D3D11RenderDevice::setBottomLevelASBuildInfo(
    RenderBottomLevelASBuildInfo &, const RenderBottomLevelASMesh *, uint32_t,
    bool, bool) {
    diagnostic("Plume D3D11: bottom-level AS build requested on unsupported backend.");
}

void D3D11RenderDevice::setTopLevelASBuildInfo(
    RenderTopLevelASBuildInfo &, const RenderTopLevelASInstance *, uint32_t,
    bool, bool) {
    diagnostic("Plume D3D11: top-level AS build requested on unsupported backend.");
}

void D3D11RenderDevice::setShaderBindingTableInfo(
    RenderShaderBindingTableInfo &, const RenderShaderBindingGroups &,
    const RenderPipeline *, RenderDescriptorSet **, uint32_t) {
    diagnostic("Plume D3D11: shader binding tables are not supported.");
}

const RenderDeviceCapabilities &D3D11RenderDevice::getCapabilities() const {
    return capabilities;
}

const RenderDeviceDescription &D3D11RenderDevice::getDescription() const {
    return description;
}

RenderSampleCounts D3D11RenderDevice::getSampleCountsSupported(RenderFormat format) const {
    if (!valid) return RenderSampleCount::COUNT_0;
    const DXGI_FORMAT native = sampleFormat(format);
    if (native == DXGI_FORMAT_UNKNOWN) return RenderSampleCount::COUNT_0;
    RenderSampleCounts result = RenderSampleCount::COUNT_1;
    const UINT counts[] = {2, 4, 8};
    const RenderSampleCounts flags[] = {
        RenderSampleCount::COUNT_2, RenderSampleCount::COUNT_4,
        RenderSampleCount::COUNT_8
    };
    for (size_t i = 0; i < 3; ++i) {
        UINT quality = 0;
        if (SUCCEEDED(context.device->CheckMultisampleQualityLevels(native, counts[i], &quality)) &&
            quality > 0) result |= flags[i];
    }
    return result;
}

bool D3D11RenderDevice::beginCapture() {
    diagnostic("Plume D3D11: capture integration is not available.");
    return false;
}

bool D3D11RenderDevice::endCapture() {
    return false;
}


D3D11RenderInterface::D3D11RenderInterface(bool enableWarp)
    : allowWarp(enableWarp) {
    capabilities.shaderFormat = RenderShaderFormat::DXBC;
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return;
    for (UINT index = 0;; ++index) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        const HRESULT hr = factory->EnumAdapters1(index, &adapter);
        if (hr == DXGI_ERROR_NOT_FOUND) break;
        if (FAILED(hr)) return;
        DXGI_ADAPTER_DESC1 desc = {};
        if (FAILED(adapter->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            continue;
        deviceNames.push_back(adapterName(desc.Description));
    }
    valid = !deviceNames.empty() || allowWarp;
}

std::unique_ptr<RenderDevice> D3D11RenderInterface::createDevice(
    const std::string &preferredDeviceName) {
    if (!valid) return nullptr;
    auto device = std::make_unique<D3D11RenderDevice>(preferredDeviceName, allowWarp);
    return device->valid ? std::move(device) : nullptr;
}

const std::vector<std::string> &D3D11RenderInterface::getDeviceNames() const {
    return deviceNames;
}

const RenderInterfaceCapabilities &D3D11RenderInterface::getCapabilities() const {
    return capabilities;
}

} // namespace plume
