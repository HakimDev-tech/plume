// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#include "plume_d3d11_command_queue.h"
#include "plume_d3d11_swapchain.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <windows.h>
#include <d3d11_1.h>

namespace plume {
namespace {

void reportError(const std::string &message) noexcept {
    const std::string line = "Plume D3D11: " + message + "\n";
    OutputDebugStringA(line.c_str());
    std::fprintf(stderr, "%s", line.c_str());
}

D3D11EventSync *asEventSync(RenderCommandSemaphore *semaphore) noexcept {
    return dynamic_cast<D3D11EventSync *>(semaphore);
}

D3D11EventSync *asEventSync(RenderCommandFence *fence) noexcept {
    return dynamic_cast<D3D11EventSync *>(fence);
}

uint32_t mipExtent(uint32_t value, uint32_t mip) noexcept {
    return std::max(1u, value >> std::min(mip, 31u));
}

bool getSubresource(const D3D11Texture *texture, uint32_t mip, uint32_t array,
                    UINT &subresource, uint32_t &width, uint32_t &height,
                    uint32_t &depth) noexcept {
    if (!texture || !texture->valid || mip >= texture->desc.mipLevels ||
        array >= texture->desc.arraySize ||
        (texture->desc.dimension == RenderTextureDimension::TEXTURE_3D && array != 0))
        return false;
    width = mipExtent(texture->desc.width, mip);
    height = texture->desc.dimension == RenderTextureDimension::TEXTURE_1D
        ? 1u : mipExtent(texture->desc.height, mip);
    depth = texture->desc.dimension == RenderTextureDimension::TEXTURE_3D
        ? mipExtent(texture->desc.depth, mip) : 1u;
    subresource = D3D11CalcSubresource(mip, array, texture->desc.mipLevels);
    return true;
}

DXGI_FORMAT resolveFormat(const D3D11Texture *texture) noexcept {
    if (!texture) return DXGI_FORMAT_UNKNOWN;
    switch (texture->desc.format) {
    case RenderFormat::D16_UNORM: return DXGI_FORMAT_D16_UNORM;
    case RenderFormat::D32_FLOAT: return DXGI_FORMAT_D32_FLOAT;
    case RenderFormat::D32_FLOAT_S8_UINT: return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    default: return D3D11ToDXGIFormat(texture->desc.format);
    }
}

} // namespace

D3D11CommandList::D3D11CommandList(D3D11CommandQueue *commandQueue)
    : queue(commandQueue) {
    if (!queue || !queue->valid || !queue->deviceContext ||
        !queue->deviceContext->device) {
        error = "Cannot create command list: invalid D3D11 command queue/device.";
        reportError(error);
        return;
    }

    const HRESULT hr = queue->deviceContext->device->CreateDeferredContext(
        0, &deferredContext);
    if (FAILED(hr) || !deferredContext) {
        error = "ID3D11Device::CreateDeferredContext failed (HRESULT=" +
            std::to_string(static_cast<unsigned long>(hr)) + ").";
        reportError(error);
        return;
    }

    valid = true;
}

bool D3D11CommandList::trackUploadBuffer(const D3D11Buffer *buffer) {
    if (!buffer || buffer->desc.heapType != RenderHeapType::UPLOAD) return true;
    auto *mutableBuffer = const_cast<D3D11Buffer *>(buffer);
    auto it = std::find_if(uploadBuffers.begin(), uploadBuffers.end(),
        [&](const UploadBufferUse &use) { return use.buffer == mutableBuffer; });
    if (it == uploadBuffers.end()) {
        UploadBufferUse use;
        use.buffer = mutableBuffer;
        use.constantPageVersions.assign(buffer->constantPages.size(), ~uint64_t(0));
        uploadBuffers.emplace_back(std::move(use));
        it = std::prev(uploadBuffers.end());
    }
    if (it->primaryVersion != buffer->uploadVersion) {
        if (!mutableBuffer->flushUploadData(deferredContext.Get())) {
            reject("flushing a persistently mapped D3D11 vertex/index/copy upload buffer failed");
            return false;
        }
        it->primaryVersion = buffer->uploadVersion;
    }
    return true;
}

bool D3D11CommandList::trackConstantPage(
    const D3D11Buffer *buffer, uint32_t pageIndex) {
    if (!buffer || buffer->desc.heapType != RenderHeapType::UPLOAD) return true;
    auto *mutableBuffer = const_cast<D3D11Buffer *>(buffer);
    if (pageIndex >= buffer->constantPages.size()) {
        reject("constant upload page index is out of range");
        return false;
    }
    auto it = std::find_if(uploadBuffers.begin(), uploadBuffers.end(),
        [&](const UploadBufferUse &use) { return use.buffer == mutableBuffer; });
    if (it == uploadBuffers.end()) {
        UploadBufferUse use;
        use.buffer = mutableBuffer;
        use.constantPageVersions.assign(buffer->constantPages.size(), ~uint64_t(0));
        uploadBuffers.emplace_back(std::move(use));
        it = std::prev(uploadBuffers.end());
    }
    if (it->constantPageVersions[pageIndex] != buffer->uploadVersion) {
        if (!mutableBuffer->flushConstantPage(pageIndex, deferredContext.Get())) {
            reject("flushing a persistently mapped D3D11 constant-buffer page failed");
            return false;
        }
        it->constantPageVersions[pageIndex] = buffer->uploadVersion;
    }
    return true;
}

void D3D11CommandList::reject(const std::string &operation) noexcept {
    valid = false;
    executable = false;
    error = "Unsupported D3D11 command-list operation: " + operation + ".";
    reportError(error);
}

void D3D11CommandList::begin() {
    if (!valid || !deferredContext || recording) {
        reject("begin (invalid state or nested recording)");
        return;
    }

    finishedCommands.Reset();
    deferredContext->ClearState();
    activeGraphicsPipelineLayout = nullptr;
    activeGraphicsPipeline = nullptr;
    activeFramebuffer = nullptr;
    scissorRectSet = false;
    graphicsPushConstantBuffers.clear();
    graphicsPushConstantData.clear();
    std::fill(std::begin(boundGraphicsDescriptorSets),
              std::end(boundGraphicsDescriptorSets), nullptr);
    uploadBuffers.clear();
    recording = true;
    executable = false;
    error.clear();
}

void D3D11CommandList::end() {
    if (!recording || !deferredContext) {
        reject("end (command list is not recording)");
        return;
    }

    recording = false;
    if (!valid) return;

    const HRESULT hr = deferredContext->FinishCommandList(FALSE, &finishedCommands);
    if (FAILED(hr) || !finishedCommands) {
        reject("FinishCommandList failed (HRESULT=" +
            std::to_string(static_cast<unsigned long>(hr)) + ")");
        return;
    }

    executable = true;
}

void D3D11CommandList::barriers(
    RenderBarrierStages,
    const RenderBufferBarrier *bufferBarriers,
    uint32_t bufferBarriersCount,
    const RenderTextureBarrier *textureBarriers,
    uint32_t textureBarriersCount) {
    if (!recording || !valid) {
        reject("barriers outside recording");
        return;
    }
    if ((bufferBarriersCount != 0 && bufferBarriers == nullptr) ||
        (textureBarriersCount != 0 && textureBarriers == nullptr)) {
        reject("barriers with a non-zero count and null array");
        return;
    }
    for (uint32_t i = 0; i < bufferBarriersCount; ++i) {
        auto *buffer = dynamic_cast<D3D11Buffer *>(bufferBarriers[i].buffer);
        if (!buffer || !buffer->valid ||
            (bufferBarriers[i].accessBits & ~(RenderBufferAccess::READ | RenderBufferAccess::WRITE))) {
            reject("barriers contains a foreign buffer or invalid access mask");
            return;
        }
    }
    for (uint32_t i = 0; i < textureBarriersCount; ++i) {
        auto *texture = dynamic_cast<D3D11Texture *>(textureBarriers[i].texture);
        if (!texture || !texture->valid ||
            textureBarriers[i].layout == RenderTextureLayout::UNKNOWN) {
            reject("barriers contains a foreign texture or UNKNOWN layout");
            return;
        }
    }
    // D3D11 tracks resource states implicitly. The resource arguments are
    // validated above; native binding calls perform the required hazard
    // unbinding. No D3D12-style transition barrier is emitted.
}

void D3D11CommandList::drawInstanced(uint32_t vertexCount, uint32_t instanceCount,
                                     uint32_t startVertex, uint32_t startInstance) {
    if (!recording || !valid || !deferredContext || !activeGraphicsPipeline ||
        !activeGraphicsPipelineLayout) {
        reject("DrawInstanced requires an active graphics pipeline and pipeline layout");
        return;
    }
    deferredContext->DrawInstanced(vertexCount, instanceCount, startVertex, startInstance);
}

void D3D11CommandList::drawIndexedInstanced(uint32_t indexCount, uint32_t instanceCount,
                                            uint32_t startIndex, int32_t baseVertex,
                                            uint32_t startInstance) {
    if (!recording || !valid || !deferredContext || !activeGraphicsPipeline ||
        !activeGraphicsPipelineLayout) {
        reject("DrawIndexedInstanced requires an active graphics pipeline and pipeline layout");
        return;
    }
    deferredContext->DrawIndexedInstanced(indexCount, instanceCount, startIndex,
                                          baseVertex, startInstance);
}

void D3D11CommandList::dispatch(uint32_t, uint32_t, uint32_t) { reject("dispatch/compute"); }
void D3D11CommandList::traceRays(uint32_t, uint32_t, uint32_t, RenderBufferReference, const RenderShaderBindingGroupsInfo &) { reject("traceRays/ray tracing"); }
void D3D11CommandList::setPipeline(const RenderPipeline *pipeline) {
    auto *graphics = dynamic_cast<const D3D11GraphicsPipeline *>(pipeline);
    if (!recording || !valid || !deferredContext || !graphics || !graphics->valid || graphics->context != queue->deviceContext) {
        reject("setPipeline requires a valid D3D11 graphics pipeline");
        return;
    }
    if (activeGraphicsPipelineLayout && activeGraphicsPipelineLayout != graphics->pipelineLayout) {
        reject("graphics pipeline layout does not match the active layout");
        return;
    }
    activeGraphicsPipeline = graphics;
    deferredContext->VSSetShader(graphics->vertexShader.Get(), nullptr, 0);
    deferredContext->GSSetShader(graphics->geometryShader.Get(), nullptr, 0);
    deferredContext->PSSetShader(graphics->pixelShader.Get(), nullptr, 0);
    deferredContext->IASetInputLayout(graphics->inputLayout.Get());
    deferredContext->IASetPrimitiveTopology(graphics->topology);
    deferredContext->RSSetState(graphics->rasterizerState.Get());
    const FLOAT blendFactor[4] = {0, 0, 0, 0};
    deferredContext->OMSetBlendState(graphics->blendState.Get(), blendFactor, 0xFFFFFFFF);
    deferredContext->OMSetDepthStencilState(graphics->depthStencilState.Get(),
                                            graphics->stencilReference);
}
void D3D11CommandList::setComputePipelineLayout(const RenderPipelineLayout *) { reject("setComputePipelineLayout"); }
void D3D11CommandList::setComputePushConstants(uint32_t, const void *, uint32_t, uint32_t) { reject("setComputePushConstants"); }
void D3D11CommandList::setComputeDescriptorSet(RenderDescriptorSet *, uint32_t) { reject("setComputeDescriptorSet"); }
void D3D11CommandList::setGraphicsPipelineLayout(const RenderPipelineLayout *layout) {
    auto *native = dynamic_cast<const D3D11PipelineLayout *>(layout);
    if (!recording || !valid || !deferredContext || !native || !native->valid) {
        reject("setGraphicsPipelineLayout requires a valid D3D11 pipeline layout");
        return;
    }
    // A layout switch invalidates the current pipeline binding. The caller
    // must bind a pipeline compatible with the new layout before drawing.
    if (activeGraphicsPipeline && activeGraphicsPipeline->pipelineLayout != native)
        activeGraphicsPipeline = nullptr;
    activeGraphicsPipelineLayout = native;
    graphicsPushConstantBuffers.clear();
    graphicsPushConstantData.clear();
    std::fill(std::begin(boundGraphicsDescriptorSets),
              std::end(boundGraphicsDescriptorSets), nullptr);
    for (const auto &range : native->pushConstantRanges) {
        const UINT byteWidth = (range.size + 15u) & ~15u;
        if (!byteWidth || byteWidth > 65536u) {
            reject("push-constant range exceeds the D3D11 constant-buffer limit");
            return;
        }
        D3D11_BUFFER_DESC desc = {};
        desc.ByteWidth = byteWidth;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
        const HRESULT hr = queue->deviceContext->device->CreateBuffer(&desc, nullptr, &buffer);
        if (FAILED(hr)) {
            reject("failed to allocate a D3D11 push-constant buffer");
            return;
        }
        graphicsPushConstantBuffers.emplace_back(std::move(buffer));
        graphicsPushConstantData.emplace_back(byteWidth, 0);
    }
}

void D3D11CommandList::setGraphicsPushConstants(uint32_t rangeIndex, const void *data,
                                                uint32_t offset, uint32_t size) {
    if (!recording || !valid || !deferredContext || !activeGraphicsPipelineLayout ||
        !data || rangeIndex >= activeGraphicsPipelineLayout->pushConstantRanges.size() ||
        rangeIndex >= graphicsPushConstantBuffers.size()) {
        reject("setGraphicsPushConstants received invalid range/data/state");
        return;
    }
    const auto &range = activeGraphicsPipelineLayout->pushConstantRanges[rangeIndex];
    if (!size) size = range.size - std::min(range.size, offset);
    if (offset > range.size || size > range.size - offset ||
        (offset & 3u) || (size & 3u)) {
        reject("push-constant update exceeds its declared range or violates 4-byte alignment");
        return;
    }
    auto &shadow = graphicsPushConstantData[rangeIndex];
    std::vector<uint8_t> remappedPushConstants;
    const void *pushData = data;
    constexpr uint32_t imguiTextureIndexOffset = 36; // ImGuiPushConstants::texture2DDescriptorIndex
    if (activeGraphicsPipelineLayout->descriptorSetRanges.size() == 2 &&
        boundGraphicsDescriptorSets[0] && boundGraphicsDescriptorSets[0]->boundless &&
        offset <= imguiTextureIndexOffset &&
        size >= imguiTextureIndexOffset + sizeof(uint32_t) - offset) {
        const size_t localIndexOffset = imguiTextureIndexOffset - offset;
        uint32_t logicalIndex = 0;
        std::memcpy(&logicalIndex,
                    static_cast<const uint8_t *>(data) + localIndexOffset,
                    sizeof(logicalIndex));
        const uint32_t logicalDescriptor = logicalIndex & 0x7fffffffu;
        auto *textureSet = boundGraphicsDescriptorSets[0];
        if (logicalDescriptor >= textureSet->entries.size() ||
            !textureSet->entries[logicalDescriptor].assigned ||
            !textureSet->entries[logicalDescriptor].shaderResource) {
            reject("ImGui bindless texture index does not reference an assigned D3D11 SRV");
            return;
        }
        ID3D11ShaderResourceView *view =
            textureSet->entries[logicalDescriptor].shaderResource.Get();
        deferredContext->VSSetShaderResources(1, 1, &view);
        deferredContext->GSSetShaderResources(1, 1, &view);
        deferredContext->PSSetShaderResources(1, 1, &view);
        remappedPushConstants.assign(static_cast<const uint8_t *>(data),
                                     static_cast<const uint8_t *>(data) + size);
        // ImGui reserves descriptor index zero as the "no texture" sentinel.
        const uint32_t physicalIndex = 1u | (logicalIndex & 0x80000000u);
        std::memcpy(remappedPushConstants.data() + localIndexOffset,
                    &physicalIndex, sizeof(physicalIndex));
        pushData = remappedPushConstants.data();
    } else if (activeGraphicsPipelineLayout->descriptorSetRanges.size() == 4 &&
        activeGraphicsPipelineLayout->rootDescriptors.size() == 3 &&
        range.binding == 3 && range.size == sizeof(uint32_t) &&
        boundGraphicsDescriptorSets[0] && boundGraphicsDescriptorSets[0]->boundless &&
        (!boundGraphicsDescriptorSets[1] || boundGraphicsDescriptorSets[1]->boundless) &&
        (!boundGraphicsDescriptorSets[2] || boundGraphicsDescriptorSets[2]->boundless) &&
        (!boundGraphicsDescriptorSets[3] || boundGraphicsDescriptorSets[3]->boundless) &&
        offset == 0 && size >= sizeof(uint32_t)) {
        // copy_common.hlsli and the MSAA resolve shaders expose one logical
        // ResourceDescriptorIndex. All four bindless sets remain attached to
        // the command list, so identify this compact push-constant layout by
        // its three root CBVs and b3 range, then bind the selected source SRV
        // explicitly at t0 for the DXBC SM5 shader.
        uint32_t logicalIndex = 0;
        std::memcpy(&logicalIndex, data, sizeof(logicalIndex));
        auto *textureSet = boundGraphicsDescriptorSets[0];
        if (logicalIndex >= textureSet->entries.size() ||
            !textureSet->entries[logicalIndex].assigned ||
            !textureSet->entries[logicalIndex].shaderResource) {
            reject("copy shader bindless texture index does not reference an assigned D3D11 SRV");
            return;
        }
        ID3D11ShaderResourceView *view =
            textureSet->entries[logicalIndex].shaderResource.Get();
        deferredContext->VSSetShaderResources(0, 1, &view);
        deferredContext->GSSetShaderResources(0, 1, &view);
        deferredContext->PSSetShaderResources(0, 1, &view);
        remappedPushConstants.assign(static_cast<const uint8_t *>(data),
                                     static_cast<const uint8_t *>(data) + size);
        const uint32_t physicalIndex = 0;
        std::memcpy(remappedPushConstants.data(), &physicalIndex,
                    sizeof(physicalIndex));
        pushData = remappedPushConstants.data();
    }
    std::memcpy(shadow.data() + offset, pushData, size);
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(deferredContext->Map(graphicsPushConstantBuffers[rangeIndex].Get(), 0,
                                    D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        reject("mapping D3D11 push-constant buffer failed");
        return;
    }
    std::memcpy(mapped.pData, shadow.data(), shadow.size());
    deferredContext->Unmap(graphicsPushConstantBuffers[rangeIndex].Get(), 0);

    const UINT slot = range.binding;
    ID3D11Buffer *buffer = graphicsPushConstantBuffers[rangeIndex].Get();
    if (range.stageFlags & RenderShaderStageFlag::VERTEX)
        deferredContext->VSSetConstantBuffers(slot, 1, &buffer);
    if (range.stageFlags & RenderShaderStageFlag::GEOMETRY)
        deferredContext->GSSetConstantBuffers(slot, 1, &buffer);
    if (range.stageFlags & RenderShaderStageFlag::PIXEL)
        deferredContext->PSSetConstantBuffers(slot, 1, &buffer);
}

void D3D11CommandList::setGraphicsDescriptorSet(RenderDescriptorSet *descriptorSet,
                                                uint32_t setIndex) {
    auto *native = dynamic_cast<D3D11DescriptorSet *>(descriptorSet);
    if (!recording || !valid || !deferredContext || !activeGraphicsPipelineLayout ||
        !native || !native->valid || native->context != queue->deviceContext ||
        setIndex >= activeGraphicsPipelineLayout->descriptorSetRanges.size()) {
        reject("setGraphicsDescriptorSet requires a valid descriptor set and matching pipeline layout");
        return;
    }
    const auto &expected = activeGraphicsPipelineLayout->descriptorSetRanges[setIndex];
    if (expected.size() != native->ranges.size()) {
        reject("descriptor set range count does not match active pipeline layout");
        return;
    }
    for (size_t i = 0; i < expected.size(); ++i) {
        if (expected[i].type != native->ranges[i].type ||
            expected[i].binding != native->ranges[i].binding ||
            expected[i].count != native->ranges[i].count) {
            reject("descriptor set layout is incompatible with active pipeline layout");
            return;
        }
    }
    if (native->boundless) {
        if (setIndex >= std::size(boundGraphicsDescriptorSets)) {
            reject("boundless descriptor set index exceeds the D3D11 remapping table");
            return;
        }
        boundGraphicsDescriptorSets[setIndex] = native;
        // The ImGui layout has one logical texture table and one sampler
        // table; its sampler is fixed at s0 rather than indexed by SharedConstants.
        if (activeGraphicsPipelineLayout->descriptorSetRanges.size() == 2 &&
            setIndex == 1 && !native->ranges.empty() &&
            native->ranges[0].type == RenderDescriptorRangeType::SAMPLER) {
            if (native->entries.empty() || !native->entries[0].assigned ||
                !native->entries[0].sampler) {
                reject("ImGui boundless sampler table has no initialized sampler at index zero");
                return;
            }
            ID3D11SamplerState *sampler = native->entries[0].sampler.Get();
            deferredContext->VSSetSamplers(0, 1, &sampler);
            deferredContext->GSSetSamplers(0, 1, &sampler);
            deferredContext->PSSetSamplers(0, 1, &sampler);
        }
        return;
    }
    if (setIndex < std::size(boundGraphicsDescriptorSets))
        boundGraphicsDescriptorSets[setIndex] = native;
    for (const auto &entry : native->entries) {
        if (!entry.assigned) {
            reject("descriptor set contains an uninitialized descriptor");
            return;
        }
        const UINT slot = entry.slot;
        switch (entry.type) {
        case RenderDescriptorRangeType::CONSTANT_BUFFER: {
            if (!trackConstantPage(entry.sourceBuffer, 0)) return;
            ID3D11Buffer *buffer = entry.constantBuffer.Get();
            Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context1;
            deferredContext->QueryInterface(IID_PPV_ARGS(&context1));
            if (context1) {
                const UINT first = 0;
                const UINT count = entry.numConstants;
                context1->VSSetConstantBuffers1(slot, 1, &buffer, &first, &count);
                context1->GSSetConstantBuffers1(slot, 1, &buffer, &first, &count);
                context1->PSSetConstantBuffers1(slot, 1, &buffer, &first, &count);
            } else {
                if (!entry.fullBufferRange || entry.numConstants * 16u > 65536u) {
                    reject("D3D11.0 requires a full constant-buffer descriptor range no larger than 64 KiB");
                    return;
                }
                deferredContext->VSSetConstantBuffers(slot, 1, &buffer);
                deferredContext->GSSetConstantBuffers(slot, 1, &buffer);
                deferredContext->PSSetConstantBuffers(slot, 1, &buffer);
            }
            break;
        }
        case RenderDescriptorRangeType::BYTE_ADDRESS_BUFFER: {
            ID3D11ShaderResourceView *view = entry.shaderResource.Get();
            deferredContext->VSSetShaderResources(slot, 1, &view);
            deferredContext->GSSetShaderResources(slot, 1, &view);
            deferredContext->PSSetShaderResources(slot, 1, &view);
            break;
        }
        case RenderDescriptorRangeType::TEXTURE: {
            ID3D11ShaderResourceView *view = entry.shaderResource.Get();
            deferredContext->VSSetShaderResources(slot, 1, &view);
            deferredContext->GSSetShaderResources(slot, 1, &view);
            deferredContext->PSSetShaderResources(slot, 1, &view);
            break;
        }
        case RenderDescriptorRangeType::SAMPLER: {
            ID3D11SamplerState *sampler = entry.sampler.Get();
            deferredContext->VSSetSamplers(slot, 1, &sampler);
            deferredContext->GSSetSamplers(slot, 1, &sampler);
            deferredContext->PSSetSamplers(slot, 1, &sampler);
            break;
        }
        default:
            reject("descriptor set contains an unsupported D3D11 descriptor type");
            return;
        }
    }
}

void D3D11CommandList::setGraphicsRootDescriptor(RenderBufferReference reference,
                                                  uint32_t rootDescriptorIndex) {
    if (!recording || !valid || !deferredContext || !activeGraphicsPipelineLayout ||
        rootDescriptorIndex >= activeGraphicsPipelineLayout->rootDescriptors.size()) {
        reject("setGraphicsRootDescriptor received invalid layout/index/state");
        return;
    }
    const auto &root = activeGraphicsPipelineLayout->rootDescriptors[rootDescriptorIndex];
    auto *buffer = dynamic_cast<const D3D11Buffer *>(reference.ref);
    if (!buffer || !buffer->valid || buffer->context != queue->deviceContext || !(buffer->desc.flags & RenderBufferFlag::CONSTANT) ||
        reference.offset >= buffer->desc.size || (reference.offset & 15u)) {
        reject("root CBV requires a valid constant buffer and 16-byte-aligned in-range offset");
        return;
    }
    // The game renderer's fourth descriptor table is virtualized through the
    // 16 texture/sampler indices in SharedConstants. Rebind only the resources
    // referenced by this draw and rewrite those indices to the physical slots.
    struct SharedConstantsLayout {
        uint32_t texture2DIndices[16];
        uint32_t texture3DIndices[16];
        uint32_t textureCubeIndices[16];
        uint32_t samplerIndices[16];
        uint32_t booleans;
        uint32_t swappedTexcoords;
        float halfPixelOffsetX;
        float halfPixelOffsetY;
        float alphaThreshold;
    };
    struct GammaConstantsLayout {
        float gammaR;
        float gammaG;
        float gammaB;
        uint32_t textureDescriptorIndex;
        int32_t viewportOffsetX;
        int32_t viewportOffsetY;
        int32_t viewportWidth;
        int32_t viewportHeight;
    };
    if (rootDescriptorIndex == 2 && activeGraphicsPipeline &&
        activeGraphicsPipeline->usesMovieDescriptorLayout &&
        activeGraphicsPipelineLayout->descriptorSetRanges.size() >= 4 &&
        boundGraphicsDescriptorSets[0] && boundGraphicsDescriptorSets[0]->boundless &&
        boundGraphicsDescriptorSets[3] && boundGraphicsDescriptorSets[3]->boundless &&
        buffer->desc.heapType == RenderHeapType::UPLOAD && !buffer->uploadMapped &&
        reference.offset <= buffer->uploadData.size() &&
        288u <= buffer->uploadData.size() - reference.offset) {
        auto *textureSet = boundGraphicsDescriptorSets[0];
        auto *samplerSet = boundGraphicsDescriptorSets[3];
        std::array<uint8_t, 288> constants = {};
        std::memcpy(constants.data(), buffer->uploadData.data() + reference.offset,
                    constants.size());
        for (UINT i = 0; i < 5; ++i) {
            uint32_t textureIndex = 0;
            uint32_t samplerIndex = 0;
            std::memcpy(&textureIndex, constants.data() + i * sizeof(uint32_t),
                        sizeof(textureIndex));
            std::memcpy(&samplerIndex, constants.data() + 64u + i * sizeof(uint32_t),
                        sizeof(samplerIndex));
            if (textureIndex >= textureSet->entries.size() ||
                !textureSet->entries[textureIndex].assigned ||
                !textureSet->entries[textureIndex].shaderResource ||
                samplerIndex >= samplerSet->entries.size() ||
                !samplerSet->entries[samplerIndex].assigned ||
                !samplerSet->entries[samplerIndex].sampler) {
                reject("movie SharedConstants references an unassigned texture or sampler descriptor");
                return;
            }
            ID3D11ShaderResourceView *view =
                textureSet->entries[textureIndex].shaderResource.Get();
            ID3D11SamplerState *sampler =
                samplerSet->entries[samplerIndex].sampler.Get();
            deferredContext->VSSetShaderResources(i, 1, &view);
            deferredContext->GSSetShaderResources(i, 1, &view);
            deferredContext->PSSetShaderResources(i, 1, &view);
            deferredContext->VSSetSamplers(i, 1, &sampler);
            deferredContext->GSSetSamplers(i, 1, &sampler);
            deferredContext->PSSetSamplers(i, 1, &sampler);
            const uint32_t physicalIndex = i;
            std::memcpy(constants.data() + i * sizeof(uint32_t),
                        &physicalIndex, sizeof(physicalIndex));
            std::memcpy(constants.data() + 64u + i * sizeof(uint32_t),
                        &physicalIndex, sizeof(physicalIndex));
        }
        if (!remappedSharedConstantBuffer) {
            D3D11_BUFFER_DESC desc = {};
            desc.ByteWidth = static_cast<UINT>(constants.size());
            desc.Usage = D3D11_USAGE_DYNAMIC;
            desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            const HRESULT hr = queue->deviceContext->device->CreateBuffer(
                &desc, nullptr, &remappedSharedConstantBuffer);
            if (FAILED(hr) || !remappedSharedConstantBuffer) {
                reject("creating the D3D11 movie SharedConstants CBV failed");
                return;
            }
        }
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(deferredContext->Map(remappedSharedConstantBuffer.Get(), 0,
                D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            reject("mapping the D3D11 movie SharedConstants CBV failed");
            return;
        }
        std::memcpy(mapped.pData, constants.data(), constants.size());
        deferredContext->Unmap(remappedSharedConstantBuffer.Get(), 0);
        Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context1;
        deferredContext->QueryInterface(IID_PPV_ARGS(&context1));
        ID3D11Buffer *nativeBuffer = remappedSharedConstantBuffer.Get();
        if (context1) {
            const UINT first = 0;
            const UINT count = static_cast<UINT>(constants.size() / 16u);
            context1->VSSetConstantBuffers1(root.shaderRegister, 1, &nativeBuffer, &first, &count);
            context1->GSSetConstantBuffers1(root.shaderRegister, 1, &nativeBuffer, &first, &count);
            context1->PSSetConstantBuffers1(root.shaderRegister, 1, &nativeBuffer, &first, &count);
        } else {
            deferredContext->VSSetConstantBuffers(root.shaderRegister, 1, &nativeBuffer);
            deferredContext->GSSetConstantBuffers(root.shaderRegister, 1, &nativeBuffer);
            deferredContext->PSSetConstantBuffers(root.shaderRegister, 1, &nativeBuffer);
        }
        return;
    }

    if (rootDescriptorIndex == 2 &&
        activeGraphicsPipelineLayout->descriptorSetRanges.size() >= 4 &&
        boundGraphicsDescriptorSets[0] && boundGraphicsDescriptorSets[0]->boundless &&
        !boundGraphicsDescriptorSets[1] && !boundGraphicsDescriptorSets[2] &&
        !boundGraphicsDescriptorSets[3] &&
        buffer->desc.heapType == RenderHeapType::UPLOAD && !buffer->uploadMapped &&
        reference.offset <= buffer->uploadData.size() &&
        sizeof(GammaConstantsLayout) <= buffer->uploadData.size() - reference.offset) {
        GammaConstantsLayout constants = {};
        std::memcpy(&constants, buffer->uploadData.data() + reference.offset,
                    sizeof(constants));
        auto *textureSet = boundGraphicsDescriptorSets[0];
        const uint32_t logicalIndex = constants.textureDescriptorIndex;
        if (logicalIndex >= textureSet->entries.size() ||
            !textureSet->entries[logicalIndex].assigned ||
            !textureSet->entries[logicalIndex].shaderResource) {
            reject("gamma correction texture index does not reference an assigned D3D11 SRV");
            return;
        }
        ID3D11ShaderResourceView *view =
            textureSet->entries[logicalIndex].shaderResource.Get();
        deferredContext->VSSetShaderResources(0, 1, &view);
        deferredContext->GSSetShaderResources(0, 1, &view);
        deferredContext->PSSetShaderResources(0, 1, &view);
        constants.textureDescriptorIndex = 0;
        constexpr UINT sharedBytes = 288;
        if (!remappedSharedConstantBuffer) {
            D3D11_BUFFER_DESC desc = {};
            desc.ByteWidth = sharedBytes;
            desc.Usage = D3D11_USAGE_DYNAMIC;
            desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            const HRESULT hr = queue->deviceContext->device->CreateBuffer(
                &desc, nullptr, &remappedSharedConstantBuffer);
            if (FAILED(hr) || !remappedSharedConstantBuffer) {
                reject("creating the D3D11 gamma SharedConstants CBV failed");
                return;
            }
        }
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(deferredContext->Map(remappedSharedConstantBuffer.Get(), 0,
                D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            reject("mapping the D3D11 gamma SharedConstants CBV failed");
            return;
        }
        std::memset(mapped.pData, 0, sharedBytes);
        std::memcpy(mapped.pData, &constants, sizeof(constants));
        deferredContext->Unmap(remappedSharedConstantBuffer.Get(), 0);
        Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context1;
        deferredContext->QueryInterface(IID_PPV_ARGS(&context1));
        ID3D11Buffer *nativeBuffer = remappedSharedConstantBuffer.Get();
        if (context1) {
            const UINT first = 0;
            const UINT count = 2;
            context1->VSSetConstantBuffers1(root.shaderRegister, 1, &nativeBuffer, &first, &count);
            context1->GSSetConstantBuffers1(root.shaderRegister, 1, &nativeBuffer, &first, &count);
            context1->PSSetConstantBuffers1(root.shaderRegister, 1, &nativeBuffer, &first, &count);
        } else {
            deferredContext->VSSetConstantBuffers(root.shaderRegister, 1, &nativeBuffer);
            deferredContext->GSSetConstantBuffers(root.shaderRegister, 1, &nativeBuffer);
            deferredContext->PSSetConstantBuffers(root.shaderRegister, 1, &nativeBuffer);
        }
        return;
    }

    if (rootDescriptorIndex == 2 &&
        activeGraphicsPipelineLayout->descriptorSetRanges.size() >= 4 &&
        boundGraphicsDescriptorSets[0] && boundGraphicsDescriptorSets[1] &&
        boundGraphicsDescriptorSets[2] && boundGraphicsDescriptorSets[3] &&
        boundGraphicsDescriptorSets[0]->boundless &&
        boundGraphicsDescriptorSets[1]->boundless &&
        boundGraphicsDescriptorSets[2]->boundless &&
        boundGraphicsDescriptorSets[3]->boundless &&
        buffer->desc.heapType == RenderHeapType::UPLOAD && !buffer->uploadMapped &&
        reference.offset <= buffer->uploadData.size() &&
        sizeof(SharedConstantsLayout) <= buffer->uploadData.size() - reference.offset) {
        SharedConstantsLayout constants = {};
        std::memcpy(&constants, buffer->uploadData.data() + reference.offset,
                    sizeof(constants));
        auto *texture2DSet = boundGraphicsDescriptorSets[0];
        auto *texture3DSet = boundGraphicsDescriptorSets[1];
        auto *textureCubeSet = boundGraphicsDescriptorSets[2];
        auto *samplerSet = boundGraphicsDescriptorSets[3];
        auto bindTexture = [&](D3D11DescriptorSet *set,
                               uint32_t logicalIndex, UINT slot) -> bool {
            if (!set || logicalIndex >= set->entries.size()) return false;
            const auto &entry = set->entries[logicalIndex];
            if (!entry.assigned || !entry.shaderResource) return false;
            ID3D11ShaderResourceView *view = entry.shaderResource.Get();
            deferredContext->VSSetShaderResources(slot, 1, &view);
            deferredContext->GSSetShaderResources(slot, 1, &view);
            deferredContext->PSSetShaderResources(slot, 1, &view);
            return true;
        };
        auto bindSampler = [&](uint32_t logicalIndex, UINT slot) -> bool {
            if (logicalIndex >= samplerSet->entries.size()) return false;
            const auto &entry = samplerSet->entries[logicalIndex];
            if (!entry.assigned || !entry.sampler) return false;
            ID3D11SamplerState *sampler = entry.sampler.Get();
            deferredContext->VSSetSamplers(slot, 1, &sampler);
            deferredContext->GSSetSamplers(slot, 1, &sampler);
            deferredContext->PSSetSamplers(slot, 1, &sampler);
            return true;
        };
        for (uint32_t i = 0; i < 16; ++i) {
            if (!bindTexture(texture2DSet, constants.texture2DIndices[i], i) ||
                !bindTexture(texture3DSet, constants.texture3DIndices[i], 16u + i) ||
                !bindTexture(textureCubeSet, constants.textureCubeIndices[i], 32u + i) ||
                !bindSampler(constants.samplerIndices[i], i)) {
                reject("SharedConstants references an unassigned logical texture or sampler descriptor");
                return;
            }
            constants.texture2DIndices[i] = i;
            constants.texture3DIndices[i] = i;
            constants.textureCubeIndices[i] = i;
            constants.samplerIndices[i] = i;
        }
        constexpr UINT sharedBytes =
            static_cast<UINT>((sizeof(SharedConstantsLayout) + 15u) & ~15u);
        if (!remappedSharedConstantBuffer) {
            D3D11_BUFFER_DESC desc = {};
            desc.ByteWidth = sharedBytes;
            desc.Usage = D3D11_USAGE_DYNAMIC;
            desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            const HRESULT hr = queue->deviceContext->device->CreateBuffer(
                &desc, nullptr, &remappedSharedConstantBuffer);
            if (FAILED(hr) || !remappedSharedConstantBuffer) {
                reject("creating the D3D11 remapped SharedConstants CBV failed");
                return;
            }
        }
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(deferredContext->Map(remappedSharedConstantBuffer.Get(), 0,
                D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            reject("mapping the D3D11 remapped SharedConstants CBV failed");
            return;
        }
        std::memset(mapped.pData, 0, sharedBytes);
        std::memcpy(mapped.pData, &constants, sizeof(constants));
        deferredContext->Unmap(remappedSharedConstantBuffer.Get(), 0);
        Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context1;
        deferredContext->QueryInterface(IID_PPV_ARGS(&context1));
        ID3D11Buffer *nativeBuffer = remappedSharedConstantBuffer.Get();
        if (context1) {
            const UINT first = 0;
            const UINT count = sharedBytes / 16u;
            context1->VSSetConstantBuffers1(root.shaderRegister, 1, &nativeBuffer, &first, &count);
            context1->GSSetConstantBuffers1(root.shaderRegister, 1, &nativeBuffer, &first, &count);
            context1->PSSetConstantBuffers1(root.shaderRegister, 1, &nativeBuffer, &first, &count);
        } else {
            deferredContext->VSSetConstantBuffers(root.shaderRegister, 1, &nativeBuffer);
            deferredContext->GSSetConstantBuffers(root.shaderRegister, 1, &nativeBuffer);
            deferredContext->PSSetConstantBuffers(root.shaderRegister, 1, &nativeBuffer);
        }
        return;
    }

    UINT firstConstant = 0;
    UINT numConstants = 0;
    uint32_t constantPage = 0;
    ID3D11Buffer *nativeBuffer = const_cast<D3D11Buffer *>(buffer)->getConstantPage(
        reference.offset, firstConstant, numConstants, constantPage);
    if (!nativeBuffer || !numConstants ||
        numConstants > D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT) {
        reject("root CBV offset does not resolve to a valid D3D11 64-KiB constant page");
        return;
    }
    if (!trackConstantPage(buffer, constantPage)) return;

    Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context1;
    deferredContext->QueryInterface(IID_PPV_ARGS(&context1));
    if (context1) {
        const UINT first = firstConstant;
        const UINT count = numConstants;
        context1->VSSetConstantBuffers1(root.shaderRegister, 1, &nativeBuffer, &first, &count);
        context1->GSSetConstantBuffers1(root.shaderRegister, 1, &nativeBuffer, &first, &count);
        context1->PSSetConstantBuffers1(root.shaderRegister, 1, &nativeBuffer, &first, &count);
    } else {
        if (firstConstant != 0 || numConstants * 16u > 65536u) {
            reject("D3D11.0 fallback supports only offset-zero ranges within a 64-KiB constant page");
            return;
        }
        deferredContext->VSSetConstantBuffers(root.shaderRegister, 1, &nativeBuffer);
        deferredContext->GSSetConstantBuffers(root.shaderRegister, 1, &nativeBuffer);
        deferredContext->PSSetConstantBuffers(root.shaderRegister, 1, &nativeBuffer);
    }
}
void D3D11CommandList::setRaytracingPipelineLayout(const RenderPipelineLayout *) { reject("setRaytracingPipelineLayout"); }
void D3D11CommandList::setRaytracingPushConstants(uint32_t, const void *, uint32_t, uint32_t) { reject("setRaytracingPushConstants"); }
void D3D11CommandList::setRaytracingDescriptorSet(RenderDescriptorSet *, uint32_t) { reject("setRaytracingDescriptorSet"); }
void D3D11CommandList::setIndexBuffer(const RenderIndexBufferView *view) {
    if (!recording || !valid || !deferredContext) { reject("setIndexBuffer outside recording"); return; }
    if (!view) { deferredContext->IASetIndexBuffer(nullptr, DXGI_FORMAT_UNKNOWN, 0); return; }
    auto *buffer = dynamic_cast<const D3D11Buffer *>(view->buffer.ref);
    DXGI_FORMAT format = view->format == RenderFormat::R16_UINT ? DXGI_FORMAT_R16_UINT :
                         view->format == RenderFormat::R32_UINT ? DXGI_FORMAT_R32_UINT :
                         DXGI_FORMAT_UNKNOWN;
    const UINT indexAlignment = view->format == RenderFormat::R16_UINT ? 2u : 4u;
    if (!buffer || !buffer->valid || buffer->context != queue->deviceContext || format == DXGI_FORMAT_UNKNOWN || !view->size ||
        view->buffer.offset > UINT32_MAX || (view->buffer.offset % indexAlignment) ||
        view->buffer.offset > buffer->desc.size ||
        view->size > buffer->desc.size - view->buffer.offset) {
        reject("setIndexBuffer requires a valid buffer, supported index format and in-bounds range");
        return;
    }
    if (!trackUploadBuffer(buffer)) return;
    deferredContext->IASetIndexBuffer(buffer->resource.Get(), format,
                                      static_cast<UINT>(view->buffer.offset));
}

void D3D11CommandList::setVertexBuffers(uint32_t startSlot,
    const RenderVertexBufferView *views, uint32_t viewCount, const RenderInputSlot *inputSlots) {
    if (!recording || !valid || !deferredContext ||
        (viewCount && (!views || !inputSlots)) ||
        startSlot > D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT ||
        viewCount > D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT - startSlot) {
        reject("setVertexBuffers invalid arguments or IA slot range"); return;
    }
    if (!viewCount) return;
    std::vector<ID3D11Buffer *> buffers(viewCount, nullptr);
    std::vector<UINT> strides(viewCount, 0), offsets(viewCount, 0);
    for (uint32_t i = 0; i < viewCount; ++i) {
        auto *buffer = dynamic_cast<const D3D11Buffer *>(views[i].buffer.ref);
        if (!buffer || !buffer->valid || buffer->context != queue->deviceContext || views[i].buffer.offset > UINT32_MAX ||
            views[i].buffer.offset > buffer->desc.size ||
            views[i].size > buffer->desc.size - views[i].buffer.offset) {
            reject("setVertexBuffers contains an invalid buffer/range");
            return;
        }
        if (!trackUploadBuffer(buffer)) return;
        buffers[i] = buffer->resource.Get();
        offsets[i] = static_cast<UINT>(views[i].buffer.offset);
        bool found = false;
        for (uint32_t j = 0; j < viewCount; ++j) {
            if (inputSlots[j].index == startSlot + i) {
                strides[i] = inputSlots[j].stride;
                found = true;
                break;
            }
        }
        if (!found) { reject("setVertexBuffers missing matching input slot stride"); return; }
    }
    deferredContext->IASetVertexBuffers(startSlot, viewCount, buffers.data(),
                                        strides.data(), offsets.data());
}

void D3D11CommandList::setViewports(const RenderViewport *viewports, uint32_t count) {
    if (!recording || !valid || !deferredContext || (count && !viewports) ||
        count > D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE) {
        reject("setViewports invalid arguments/count"); return;
    }
    std::vector<D3D11_VIEWPORT> native(count);
    for (uint32_t i = 0; i < count; ++i)
        native[i] = {viewports[i].x, viewports[i].y, viewports[i].width,
                     viewports[i].height, viewports[i].minDepth, viewports[i].maxDepth};
    deferredContext->RSSetViewports(count, native.empty() ? nullptr : native.data());
}

void D3D11CommandList::setScissors(const RenderRect *rects, uint32_t count) {
    if (!recording || !valid || !deferredContext || (count && !rects) ||
        count > D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE) {
        reject("setScissors invalid arguments/count"); return;
    }
    std::vector<D3D11_RECT> native(count);
    for (uint32_t i = 0; i < count; ++i)
        native[i] = {rects[i].left, rects[i].top, rects[i].right, rects[i].bottom};
    deferredContext->RSSetScissorRects(count, native.empty() ? nullptr : native.data());
    scissorRectSet = true;
}

void D3D11CommandList::setFramebuffer(const RenderFramebuffer *framebuffer) {
    if (!recording || !valid || !deferredContext) { reject("setFramebuffer outside recording"); return; }
    if (!framebuffer) {
        deferredContext->OMSetRenderTargets(0, nullptr, nullptr);
        activeFramebuffer = nullptr;
        return;
    }
    auto *native = dynamic_cast<const D3D11Framebuffer *>(framebuffer);
    if (!native || !native->valid || native->context != queue->deviceContext) { reject("setFramebuffer requires a valid same-device D3D11 framebuffer"); return; }
    std::vector<ID3D11RenderTargetView *> targets;
    targets.reserve(native->colorViews.size());
    for (const auto &view : native->colorViews) targets.push_back(view.Get());
    deferredContext->OMSetRenderTargets(static_cast<UINT>(targets.size()),
        targets.empty() ? nullptr : targets.data(), native->depthView.Get());
    activeFramebuffer = native;
    if (!scissorRectSet) {
        const D3D11_RECT fullFramebuffer = {
            0, 0, static_cast<LONG>(native->width),
            static_cast<LONG>(native->height)
        };
        deferredContext->RSSetScissorRects(1, &fullFramebuffer);
    }
}

void D3D11CommandList::setDepthBias(
    float depthBias, float depthBiasClamp, float slopeScaledDepthBias) {
    if (!recording || !valid || !deferredContext || !activeGraphicsPipeline ||
        !activeGraphicsPipeline->dynamicDepthBiasEnabled) {
        reject("setDepthBias requires an active pipeline with dynamic depth bias enabled");
        return;
    }
    if (!std::isfinite(depthBias) || !std::isfinite(depthBiasClamp) ||
        !std::isfinite(slopeScaledDepthBias)) {
        reject("setDepthBias received a non-finite value");
        return;
    }

    // D3D11 stores DepthBias as an integer, unlike the floating-point API
    // value. Round to the nearest representable integer depth-bias unit.
    const double roundedBias = std::round(static_cast<double>(depthBias));
    if (roundedBias < static_cast<double>(std::numeric_limits<INT>::min()) ||
        roundedBias > static_cast<double>(std::numeric_limits<INT>::max())) {
        reject("setDepthBias value exceeds the D3D11 integer depth-bias range");
        return;
    }
    const INT integerBias = static_cast<INT>(roundedBias);
    const auto key = std::make_tuple(
        integerBias, depthBiasClamp, slopeScaledDepthBias);

    const D3D11GraphicsPipeline *pipeline = activeGraphicsPipeline;
    std::lock_guard<std::mutex> lock(pipeline->rasterizerStateMutex);
    auto state = pipeline->dynamicRasterizerStates.find(key);
    if (state == pipeline->dynamicRasterizerStates.end()) {
        D3D11_RASTERIZER_DESC desc = pipeline->rasterizerDesc;
        desc.DepthBias = integerBias;
        desc.DepthBiasClamp = depthBiasClamp;
        desc.SlopeScaledDepthBias = slopeScaledDepthBias;
        Microsoft::WRL::ComPtr<ID3D11RasterizerState> rasterizer;
        const HRESULT hr = queue->deviceContext->device->CreateRasterizerState(
            &desc, &rasterizer);
        if (FAILED(hr)) {
            reject("creating a dynamic D3D11 rasterizer state failed (HRESULT=" +
                std::to_string(static_cast<unsigned long>(hr)) + ")");
            return;
        }
        state = pipeline->dynamicRasterizerStates.emplace(
            key, std::move(rasterizer)).first;
    }
    deferredContext->RSSetState(state->second.Get());
}

void D3D11CommandList::clearColor(uint32_t attachment, RenderColor color,
                                  const RenderRect *rects, uint32_t rectCount) {
    if (!recording || !valid || !deferredContext || !activeFramebuffer ||
        attachment >= activeFramebuffer->colorViews.size() ||
        (rectCount && !rects)) { reject("clearColor invalid framebuffer/attachment/rects"); return; }
    ID3D11RenderTargetView *view = activeFramebuffer->colorViews[attachment].Get();
    if (!rectCount) {
        deferredContext->ClearRenderTargetView(view, color.rgba);
        return;
    }
    Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context1;
    deferredContext->QueryInterface(IID_PPV_ARGS(&context1));
    if (!context1) { reject("rectangular RTV clear requires ID3D11DeviceContext1"); return; }
    std::vector<D3D11_RECT> native(rectCount);
    for (uint32_t i = 0; i < rectCount; ++i)
        native[i] = {rects[i].left, rects[i].top, rects[i].right, rects[i].bottom};
    context1->ClearView(view, color.rgba, native.data(), rectCount);
}

void D3D11CommandList::clearDepthStencil(bool clearDepth, bool clearStencil,
    float depthValue, uint32_t stencilValue, const RenderRect *rects, uint32_t rectCount) {
    if (!recording || !valid || !deferredContext || !activeFramebuffer ||
        !activeFramebuffer->depthView || (rectCount && !rects)) {
        reject("clearDepthStencil requires an active depth framebuffer and valid rectangles");
        return;
    }
    if (activeFramebuffer->depthReadOnly) {
        reject("cannot clear a read-only depth/stencil attachment");
        return;
    }
    if (rectCount) {
        reject("rectangular depth/stencil clear is not supported by this D3D11 implementation");
        return;
    }
    if (clearStencil && !RenderFormatIsStencil(activeFramebuffer->depthFormat)) {
        reject("stencil clear requested for a depth format without stencil");
        return;
    }
    UINT flags = (clearDepth ? D3D11_CLEAR_DEPTH : 0) |
                 (clearStencil ? D3D11_CLEAR_STENCIL : 0);
    if (flags) deferredContext->ClearDepthStencilView(activeFramebuffer->depthView.Get(),
        flags, depthValue, static_cast<UINT8>(stencilValue));
}
void D3D11CommandList::copyBufferRegion(
    RenderBufferReference dstReference, RenderBufferReference srcReference,
    uint64_t size) {
    auto *dst = dynamic_cast<const D3D11Buffer *>(dstReference.ref);
    auto *src = dynamic_cast<const D3D11Buffer *>(srcReference.ref);
    if (!recording || !valid || !deferredContext || !dst || !src ||
        !dst->valid || !src->valid || dst->context != queue->deviceContext ||
        src->context != queue->deviceContext || !size ||
        dstReference.offset > dst->desc.size || srcReference.offset > src->desc.size ||
        size > dst->desc.size - dstReference.offset ||
        size > src->desc.size - srcReference.offset ||
        dstReference.offset > UINT_MAX || srcReference.offset > UINT_MAX ||
        size > UINT_MAX - dstReference.offset || size > UINT_MAX - srcReference.offset ||
        (dst->desc.heapType != RenderHeapType::DEFAULT &&
         dst->desc.heapType != RenderHeapType::READBACK)) {
        reject("copyBufferRegion has incompatible resources, heap types or out-of-range byte offsets");
        return;
    }
    if (!trackUploadBuffer(src)) return;
    D3D11_BOX sourceBox = {};
    sourceBox.left = static_cast<UINT>(srcReference.offset);
    sourceBox.right = static_cast<UINT>(srcReference.offset + size);
    sourceBox.top = 0;
    sourceBox.bottom = 1;
    sourceBox.front = 0;
    sourceBox.back = 1;
    deferredContext->CopySubresourceRegion(dst->resource.Get(), 0,
        static_cast<UINT>(dstReference.offset), 0, 0, src->resource.Get(), 0,
        &sourceBox);
}

void D3D11CommandList::copyTextureRegion(
    const RenderTextureCopyLocation &dstLocation,
    const RenderTextureCopyLocation &srcLocation,
    uint32_t dstX, uint32_t dstY, uint32_t dstZ, const RenderBox *srcBox) {
    if (!recording || !valid || !deferredContext) {
        reject("copyTextureRegion outside a valid recording");
        return;
    }

    if (dstLocation.type != RenderTextureCopyType::SUBRESOURCE ||
        !dstLocation.texture) {
        reject("copyTextureRegion requires a destination texture subresource");
        return;
    }
    auto *dst = dynamic_cast<const D3D11Texture *>(dstLocation.texture);
    UINT dstSubresource = 0;
    uint32_t dstWidth = 0, dstHeight = 0, dstDepth = 0;
    if (!dst || dst->context != queue->deviceContext ||
        !getSubresource(dst, dstLocation.subresource.mipLevel,
                        dstLocation.subresource.arrayIndex, dstSubresource,
                        dstWidth, dstHeight, dstDepth)) {
        reject("copyTextureRegion destination is foreign or has an invalid subresource");
        return;
    }

    if (srcLocation.type == RenderTextureCopyType::SUBRESOURCE &&
        srcLocation.texture) {
        auto *src = dynamic_cast<const D3D11Texture *>(srcLocation.texture);
        UINT srcSubresource = 0;
        uint32_t srcWidth = 0, srcHeight = 0, srcDepth = 0;
        if (!src || src->context != queue->deviceContext ||
            !getSubresource(src, srcLocation.subresource.mipLevel,
                           srcLocation.subresource.arrayIndex, srcSubresource,
                           srcWidth, srcHeight, srcDepth) ||
            src->desc.dimension != dst->desc.dimension ||
            src->desc.format != dst->desc.format ||
            src->desc.multisampling.sampleCount != dst->desc.multisampling.sampleCount) {
            reject("copyTextureRegion texture source is incompatible with destination");
            return;
        }
        D3D11_BOX box = {};
        if (srcBox) {
            if (srcBox->left < 0 || srcBox->top < 0 || srcBox->front < 0 ||
                srcBox->right <= srcBox->left || srcBox->bottom <= srcBox->top ||
                srcBox->back <= srcBox->front ||
                static_cast<uint32_t>(srcBox->right) > srcWidth ||
                static_cast<uint32_t>(srcBox->bottom) > srcHeight ||
                static_cast<uint32_t>(srcBox->back) > srcDepth) {
                reject("copyTextureRegion source box is empty or outside the source mip");
                return;
            }
            box.left = static_cast<UINT>(srcBox->left);
            box.top = static_cast<UINT>(srcBox->top);
            box.front = static_cast<UINT>(srcBox->front);
            box.right = static_cast<UINT>(srcBox->right);
            box.bottom = static_cast<UINT>(srcBox->bottom);
            box.back = static_cast<UINT>(srcBox->back);
        } else {
            box.left = 0; box.top = 0; box.front = 0;
            box.right = srcWidth; box.bottom = srcHeight; box.back = srcDepth;
        }
        const uint32_t copyWidth = box.right - box.left;
        const uint32_t copyHeight = box.bottom - box.top;
        const uint32_t copyDepth = box.back - box.front;
        if (dstX > dstWidth || copyWidth > dstWidth - dstX ||
            dstY > dstHeight || copyHeight > dstHeight - dstY ||
            dstZ > dstDepth || copyDepth > dstDepth - dstZ) {
            reject("copyTextureRegion destination region exceeds the destination mip");
            return;
        }
        deferredContext->CopySubresourceRegion(dst->resource.Get(), dstSubresource,
            dstX, dstY, dstZ, src->resource.Get(), srcSubresource, &box);
        return;
    }

    if (srcLocation.type == RenderTextureCopyType::PLACED_FOOTPRINT &&
        srcLocation.buffer) {
        auto *src = dynamic_cast<const D3D11Buffer *>(srcLocation.buffer);
        const auto &footprint = srcLocation.placedFootprint;
        if (!src || src->context != queue->deviceContext || !src->valid ||
            src->desc.heapType != RenderHeapType::UPLOAD || src->uploadMapped ||
            srcLocation.placedFootprint.format != dst->desc.format ||
            !footprint.width || !footprint.height || !footprint.depth ||
            !footprint.rowWidth || footprint.rowWidth <
                (footprint.width + RenderFormatBlockWidth(footprint.format) - 1) /
                    RenderFormatBlockWidth(footprint.format)) {
            reject("copyTextureRegion placed footprint requires a compatible D3D11 upload buffer");
            return;
        }

        const uint32_t blockWidth = RenderFormatBlockWidth(footprint.format);
        const uint32_t blockHeight = blockWidth;
        const uint32_t blockBytes = RenderFormatSize(footprint.format);
        // RHI rowWidth is expressed in format blocks (texels for 1x1
        // formats, 4x4 blocks for BC formats), matching RenderFormatSize().
        const uint64_t rowPitch =
            static_cast<uint64_t>(footprint.rowWidth) * blockBytes;
        const uint64_t rowCount = (static_cast<uint64_t>(footprint.height) +
            blockHeight - 1) / blockHeight;
        const uint64_t slicePitch = rowPitch * rowCount;
        RenderBox source = srcBox ? *srcBox :
            RenderBox(0, 0, static_cast<int32_t>(footprint.width),
                      static_cast<int32_t>(footprint.height), 0,
                      static_cast<int32_t>(footprint.depth));
        if (source.left < 0 || source.top < 0 || source.front < 0 ||
            source.right <= source.left || source.bottom <= source.top ||
            source.back <= source.front ||
            static_cast<uint32_t>(source.right) > footprint.width ||
            static_cast<uint32_t>(source.bottom) > footprint.height ||
            static_cast<uint32_t>(source.back) > footprint.depth) {
            reject("copyTextureRegion placed-footprint source box is invalid");
            return;
        }
        const uint32_t copyWidth = static_cast<uint32_t>(source.right - source.left);
        const uint32_t copyHeight = static_cast<uint32_t>(source.bottom - source.top);
        const uint32_t copyDepth = static_cast<uint32_t>(source.back - source.front);
        if (dst->desc.format != footprint.format ||
            dstX > dstWidth || copyWidth > dstWidth - dstX ||
            dstY > dstHeight || copyHeight > dstHeight - dstY ||
            dstZ > dstDepth || copyDepth > dstDepth - dstZ ||
            (dstX % blockWidth) || (dstY % blockHeight) ||
            (static_cast<uint32_t>(source.left) % blockWidth) ||
            (static_cast<uint32_t>(source.top) % blockHeight)) {
            reject("copyTextureRegion placed-footprint destination/source alignment or bounds are invalid");
            return;
        }
        const uint64_t sourceOffset = footprint.offset +
            static_cast<uint64_t>(source.front) * slicePitch +
            (static_cast<uint64_t>(source.top) / blockHeight) * rowPitch +
            (static_cast<uint64_t>(source.left) / blockWidth) * blockBytes;
        const uint64_t lastRow = (copyHeight + blockHeight - 1) / blockHeight;
        const uint64_t lastSlice = (copyDepth - 1) * slicePitch;
        const uint64_t lastBytes = ((copyWidth + blockWidth - 1) / blockWidth) * blockBytes;
        if (sourceOffset > src->uploadData.size() ||
            lastSlice > src->uploadData.size() - sourceOffset ||
            (lastRow - 1) * rowPitch > src->uploadData.size() - sourceOffset - lastSlice ||
            lastBytes > src->uploadData.size() - sourceOffset - lastSlice -
                (lastRow - 1) * rowPitch) {
            reject("copyTextureRegion placed footprint exceeds its upload buffer");
            return;
        }
        D3D11_BOX destinationBox = {};
        destinationBox.left = dstX;
        destinationBox.top = dstY;
        destinationBox.front = dstZ;
        destinationBox.right = dstX + copyWidth;
        destinationBox.bottom = dstY + copyHeight;
        destinationBox.back = dstZ + copyDepth;
        const uint8_t *data = src->uploadData.data() + sourceOffset;
        deferredContext->UpdateSubresource(dst->resource.Get(), dstSubresource,
            &destinationBox, data, static_cast<UINT>(rowPitch),
            static_cast<UINT>(slicePitch));
        return;
    }

    reject("copyTextureRegion source must be a texture subresource or an upload-buffer placed footprint");
}

void D3D11CommandList::copyBuffer(const RenderBuffer *dstBuffer,
                                 const RenderBuffer *srcBuffer) {
    auto *dst = dynamic_cast<const D3D11Buffer *>(dstBuffer);
    auto *src = dynamic_cast<const D3D11Buffer *>(srcBuffer);
    if (!recording || !valid || !deferredContext || !dst || !src ||
        !dst->valid || !src->valid || dst->context != queue->deviceContext ||
        src->context != queue->deviceContext || dst->desc.size != src->desc.size ||
        (dst->desc.heapType != RenderHeapType::DEFAULT &&
         dst->desc.heapType != RenderHeapType::READBACK)) {
        reject("copyBuffer requires compatible D3D11 buffers of equal size and a DEFAULT/READBACK destination");
        return;
    }
    if (!trackUploadBuffer(src)) return;
    deferredContext->CopyResource(dst->resource.Get(), src->resource.Get());
}

void D3D11CommandList::copyTexture(const RenderTexture *dstTexture,
                                  const RenderTexture *srcTexture) {
    auto *dst = dynamic_cast<const D3D11Texture *>(dstTexture);
    auto *src = dynamic_cast<const D3D11Texture *>(srcTexture);
    if (!recording || !valid || !deferredContext || !dst || !src ||
        !dst->valid || !src->valid || dst->context != queue->deviceContext ||
        src->context != queue->deviceContext ||
        dst->desc.dimension != src->desc.dimension ||
        dst->desc.width != src->desc.width || dst->desc.height != src->desc.height ||
        dst->desc.depth != src->desc.depth || dst->desc.mipLevels != src->desc.mipLevels ||
        dst->desc.arraySize != src->desc.arraySize || dst->desc.format != src->desc.format ||
        dst->desc.multisampling.sampleCount != src->desc.multisampling.sampleCount) {
        reject("copyTexture requires identical compatible D3D11 texture descriptions");
        return;
    }
    deferredContext->CopyResource(dst->resource.Get(), src->resource.Get());
}

void D3D11CommandList::resolveTexture(const RenderTexture *dstTexture,
                                     const RenderTexture *srcTexture) {
    auto *dst = dynamic_cast<const D3D11Texture *>(dstTexture);
    auto *src = dynamic_cast<const D3D11Texture *>(srcTexture);
    if (!recording || !valid || !deferredContext || !dst || !src ||
        !dst->valid || !src->valid || dst->context != queue->deviceContext ||
        src->context != queue->deviceContext ||
        dst->desc.dimension != RenderTextureDimension::TEXTURE_2D ||
        src->desc.dimension != RenderTextureDimension::TEXTURE_2D ||
        dst->desc.width != src->desc.width || dst->desc.height != src->desc.height ||
        dst->desc.format != src->desc.format ||
        dst->desc.multisampling.sampleCount != 1 ||
        src->desc.multisampling.sampleCount <= 1 ||
        RenderFormatIsDepth(dst->desc.format)) {
        reject("resolveTexture supports matching color 2D textures with multisampled source and single-sample destination");
        return;
    }
    const DXGI_FORMAT format = resolveFormat(dst);
    if (format == DXGI_FORMAT_UNKNOWN) {
        reject("resolveTexture destination format has no DXGI mapping");
        return;
    }
    deferredContext->ResolveSubresource(dst->resource.Get(), 0,
        src->resource.Get(), 0, format);
}

void D3D11CommandList::resolveTextureRegion(
    const RenderTexture *dstTexture, uint32_t dstX, uint32_t dstY,
    const RenderTexture *srcTexture, const RenderRect *srcRect,
    RenderResolveMode resolveMode) {
    auto *dst = dynamic_cast<const D3D11Texture *>(dstTexture);
    auto *src = dynamic_cast<const D3D11Texture *>(srcTexture);
    if (!recording || !valid || !deferredContext || !dst || !src ||
        !dst->valid || !src->valid || dst->context != queue->deviceContext ||
        src->context != queue->deviceContext ||
        dst->desc.dimension != RenderTextureDimension::TEXTURE_2D ||
        src->desc.dimension != RenderTextureDimension::TEXTURE_2D ||
        dst->desc.width != src->desc.width || dst->desc.height != src->desc.height ||
        dst->desc.format != src->desc.format ||
        dst->desc.multisampling.sampleCount != 1 ||
        src->desc.multisampling.sampleCount <= 1 ||
        dstX != 0 || dstY != 0 || srcRect ||
        resolveMode != RenderResolveMode::AVERAGE ||
        RenderFormatIsDepth(dst->desc.format)) {
        reject("D3D11 ResolveSubresource supports only full-subresource color AVERAGE resolves; depth MIN/MAX and partial resolves are unavailable");
        return;
    }
    const DXGI_FORMAT format = resolveFormat(dst);
    if (format == DXGI_FORMAT_UNKNOWN) {
        reject("resolveTextureRegion destination format has no DXGI mapping");
        return;
    }
    deferredContext->ResolveSubresource(dst->resource.Get(), 0,
        src->resource.Get(), 0, format);
}

void D3D11CommandList::buildBottomLevelAS(const RenderAccelerationStructure *, RenderBufferReference, const RenderBottomLevelASBuildInfo &) { reject("buildBottomLevelAS"); }
void D3D11CommandList::buildTopLevelAS(const RenderAccelerationStructure *, RenderBufferReference, RenderBufferReference, const RenderTopLevelASBuildInfo &) { reject("buildTopLevelAS"); }
void D3D11CommandList::discardTexture(const RenderTexture *) { reject("discardTexture (D3D12-only operation)"); }
void D3D11CommandList::resetQueryPool(
    const RenderQueryPool *queryPool, uint32_t first, uint32_t count) {
    auto *native = const_cast<D3D11TimestampQueryPool *>(
        dynamic_cast<const D3D11TimestampQueryPool *>(queryPool));
    if (!recording || !valid || !deferredContext || !native ||
        native->deviceContext != queue->deviceContext ||
        !native->beginRange(deferredContext.Get(), first, count)) {
        reject("resetQueryPool requires a valid timestamp pool, range and recording context");
    }
}

void D3D11CommandList::writeTimestamp(
    const RenderQueryPool *queryPool, uint32_t queryIndex) {
    auto *native = const_cast<D3D11TimestampQueryPool *>(
        dynamic_cast<const D3D11TimestampQueryPool *>(queryPool));
    if (!recording || !valid || !deferredContext || !native ||
        native->deviceContext != queue->deviceContext ||
        !native->writeTimestamp(deferredContext.Get(), queryIndex)) {
        reject("writeTimestamp requires an active range in a compatible timestamp pool");
    }
}

D3D11CommandQueue::D3D11CommandQueue(
    D3D11DeviceContext *context, RenderCommandListType commandListType)
    : deviceContext(context), type(commandListType) {
    if (!deviceContext || !deviceContext->isValid()) {
        error = "Cannot create command queue: invalid D3D11 device context.";
    } else if (type != RenderCommandListType::DIRECT &&
               type != RenderCommandListType::COPY) {
        error = "D3D11 supports serialized DIRECT and COPY queues; COMPUTE is unavailable.";
    } else {
        valid = true;
        return;
    }
    reportError(error);
}

std::unique_ptr<RenderCommandList> D3D11CommandQueue::createCommandList() {
    if (!valid) {
        reportError("createCommandList rejected: " + error);
        return nullptr;
    }

    auto list = std::make_unique<D3D11CommandList>(this);
    if (!list->isValid()) return nullptr;
    return list;
}

std::unique_ptr<RenderSwapChain> D3D11CommandQueue::createSwapChain(
    const RenderSwapChainDesc &desc) {
    if (!valid || type != RenderCommandListType::DIRECT || !deviceContext) {
        reportError("createSwapChain rejected: invalid or non-DIRECT D3D11 queue.");
        return nullptr;
    }
    auto swapChain = std::make_unique<D3D11RenderSwapChain>(deviceContext, desc);
    if (!swapChain->valid) {
        reportError("D3D11 RenderSwapChain creation failed: " + swapChain->error);
        return nullptr;
    }
    return swapChain;
}

void D3D11CommandQueue::executeCommandLists(
    const RenderCommandList **commandLists,
    uint32_t commandListCount,
    RenderCommandSemaphore **waitSemaphores,
    uint32_t waitSemaphoreCount,
    RenderCommandSemaphore **signalSemaphores,
    uint32_t signalSemaphoreCount,
    RenderCommandFence *signalFence) {
    if (!valid || !deviceContext || !deviceContext->immediateContext ||
        (commandListCount != 0 && commandLists == nullptr) ||
        (waitSemaphoreCount != 0 && waitSemaphores == nullptr) ||
        (signalSemaphoreCount != 0 && signalSemaphores == nullptr)) {
        reportError("executeCommandLists rejected: invalid queue or argument array.");
        return;
    }

    std::lock_guard<std::mutex> lock(deviceContext->immediateContextMutex);

    std::vector<D3D11CommandList *> nativeLists;
    nativeLists.reserve(commandListCount);
    for (uint32_t i = 0; i < commandListCount; ++i) {
        auto *list = dynamic_cast<const D3D11CommandList *>(commandLists[i]);
        if (!list || list->queue != this || !list->isExecutable()) {
            reportError("executeCommandLists rejected: foreign, unfinished, or invalid command list at index " +
                        std::to_string(i) + ".");
            return;
        }
        nativeLists.push_back(const_cast<D3D11CommandList *>(list));
    }

    std::vector<D3D11EventSync *> waits;
    waits.reserve(waitSemaphoreCount);
    for (uint32_t i = 0; i < waitSemaphoreCount; ++i) {
        D3D11EventSync *sync = asEventSync(waitSemaphores[i]);
        if (!sync || !sync->isSubmitted()) {
            reportError("executeCommandLists rejected: invalid or unsignaled D3D11 wait semaphore.");
            return;
        }
        waits.push_back(sync);
    }

    std::vector<D3D11EventSync *> signals;
    signals.reserve(signalSemaphoreCount);
    for (uint32_t i = 0; i < signalSemaphoreCount; ++i) {
        D3D11EventSync *sync = asEventSync(signalSemaphores[i]);
        if (!sync) {
            reportError("executeCommandLists rejected: foreign signal semaphore.");
            return;
        }
        signals.push_back(sync);
    }

    D3D11EventSync *fence = nullptr;
    if (signalFence) {
        fence = asEventSync(signalFence);
        if (!fence) {
            reportError("executeCommandLists rejected: foreign signal fence.");
            return;
        }
    }

    // Preflight signal objects before submitting work. An event query cannot
    // be re-ended while its previous submission is still pending.
    auto canSignal = [&](D3D11EventSync *sync) {
        if (!sync->submitted || sync->completed) return true;
        bool complete = false;
        return sync->poll(deviceContext->immediateContext.Get(), &complete) && complete;
    };
    for (size_t i = 0; i < signals.size(); ++i) {
        if (!canSignal(signals[i]) ||
            std::find(signals.begin(), signals.begin() + i, signals[i]) !=
                signals.begin() + i) {
            reportError("executeCommandLists rejected: signal semaphore is still pending or duplicated.");
            return;
        }
    }
    if (fence && (!canSignal(fence) ||
        std::find(signals.begin(), signals.end(), fence) != signals.end())) {
        reportError("executeCommandLists rejected: signal fence is still pending or aliases a signal semaphore.");
        return;
    }

    // D3D11 has no GPU-side queue semaphore wait. Waiting is deliberately
    // performed on the CPU before submitting this serialized queue batch.
    for (D3D11EventSync *sync : waits) {
        if (!sync->wait(deviceContext->immediateContext.Get())) {
            reportError("executeCommandLists aborted: waiting on an event query failed.");
            return;
        }
    }

    for (D3D11CommandList *list : nativeLists) {
        deviceContext->immediateContext->ExecuteCommandList(
            list->getNativeCommandList(), FALSE);
    }

    const HRESULT deviceStatus = deviceContext->device->GetDeviceRemovedReason();
    if (FAILED(deviceStatus)) {
        reportError("executeCommandLists: D3D11 device was removed (HRESULT=" +
                    std::to_string(static_cast<unsigned long>(deviceStatus)) + ").");
        return;
    }

    // Event queries are ended after the submitted command lists, so completion
    // covers the whole batch on the immediate context.
    for (D3D11EventSync *sync : signals) {
        if (!sync->signal(deviceContext->immediateContext.Get())) {
            reportError("D3D11 signal semaphore failed after command submission.");
            return;
        }
    }
    if (fence && !fence->signal(deviceContext->immediateContext.Get())) {
        reportError("D3D11 signal fence failed after command submission.");
    }
}

void D3D11CommandQueue::waitForCommandFence(RenderCommandFence *fence) {
    auto *sync = asEventSync(fence);
    if (!valid || !sync || !deviceContext || !deviceContext->immediateContext) {
        reportError("waitForCommandFence rejected: invalid queue or foreign fence.");
        return;
    }

    std::lock_guard<std::mutex> lock(deviceContext->immediateContextMutex);
    if (!sync->wait(deviceContext->immediateContext.Get())) {
        reportError("waitForCommandFence failed: D3D11 event query wait failed.");
    }
}

} // namespace plume
