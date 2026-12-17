// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#include "plume_d3d11_command_queue.h"
#include "plume_d3d11_swapchain.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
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
    graphicsPushConstantBuffers.clear();
    graphicsPushConstantData.clear();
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
    if (activeGraphicsPipeline && activeGraphicsPipeline->pipelineLayout != native) {
        reject("pipeline layout does not match the active graphics pipeline");
        return;
    }
    activeGraphicsPipelineLayout = native;
    graphicsPushConstantBuffers.clear();
    graphicsPushConstantData.clear();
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
    std::memcpy(shadow.data() + offset, data, size);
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
    for (const auto &entry : native->entries) {
        if (!entry.assigned) {
            reject("descriptor set contains an uninitialized descriptor");
            return;
        }
        const UINT slot = entry.slot;
        switch (entry.type) {
        case RenderDescriptorRangeType::CONSTANT_BUFFER: {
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
    const UINT firstConstant = static_cast<UINT>(reference.offset / 16u);
    const UINT numConstants = static_cast<UINT>((buffer->desc.size - reference.offset) / 16u);
    if (!numConstants || numConstants > D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT) {
        reject("root CBV range exceeds D3D11 limits");
        return;
    }

    Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context1;
    deferredContext->QueryInterface(IID_PPV_ARGS(&context1));
    ID3D11Buffer *nativeBuffer = buffer->resource.Get();
    if (context1) {
        const UINT first = firstConstant;
        const UINT count = numConstants;
        context1->VSSetConstantBuffers1(root.shaderRegister, 1, &nativeBuffer, &first, &count);
        context1->GSSetConstantBuffers1(root.shaderRegister, 1, &nativeBuffer, &first, &count);
        context1->PSSetConstantBuffers1(root.shaderRegister, 1, &nativeBuffer, &first, &count);
    } else {
        if (reference.offset != 0 || buffer->desc.size > 65536u) {
            reject("D3D11.0 fallback supports only offset-zero constant buffers up to 64 KiB");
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
}

void D3D11CommandList::setDepthBias(float, float, float) {
    reject("setDepthBias requires a dynamic-rasterizer-state implementation");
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
void D3D11CommandList::copyBufferRegion(RenderBufferReference, RenderBufferReference, uint64_t) { reject("copyBufferRegion"); }
void D3D11CommandList::copyTextureRegion(const RenderTextureCopyLocation &, const RenderTextureCopyLocation &, uint32_t, uint32_t, uint32_t, const RenderBox *) { reject("copyTextureRegion"); }
void D3D11CommandList::copyBuffer(const RenderBuffer *, const RenderBuffer *) { reject("copyBuffer"); }
void D3D11CommandList::copyTexture(const RenderTexture *, const RenderTexture *) { reject("copyTexture"); }
void D3D11CommandList::resolveTexture(const RenderTexture *, const RenderTexture *) { reject("resolveTexture"); }
void D3D11CommandList::resolveTextureRegion(const RenderTexture *, uint32_t, uint32_t, const RenderTexture *, const RenderRect *, RenderResolveMode) { reject("resolveTextureRegion"); }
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
    } else if (type != RenderCommandListType::DIRECT) {
        error = "D3D11 currently supports only a serialized DIRECT queue; COMPUTE/COPY queues are unavailable.";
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

    std::lock_guard<std::mutex> lock(submissionMutex);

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

    std::lock_guard<std::mutex> lock(submissionMutex);
    if (!sync->wait(deviceContext->immediateContext.Get())) {
        reportError("waitForCommandFence failed: D3D11 event query wait failed.");
    }
}

} // namespace plume
