// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#include "plume_d3d11_command_queue.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <windows.h>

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
    // D3D11 has implicit resource-state tracking. This is intentionally not
    // translated into a native command; binding hazards must be handled by
    // the resource-binding implementation, which is not part of this slice.
}

void D3D11CommandList::drawInstanced(
    uint32_t vertexCountPerInstance, uint32_t instanceCount,
    uint32_t startVertexLocation, uint32_t startInstanceLocation) {
    if (!recording || !valid || !deferredContext) {
        reject("DrawInstanced outside recording");
        return;
    }
    deferredContext->DrawInstanced(vertexCountPerInstance, instanceCount,
                                   startVertexLocation, startInstanceLocation);
}

void D3D11CommandList::drawIndexedInstanced(
    uint32_t indexCountPerInstance, uint32_t instanceCount,
    uint32_t startIndexLocation, int32_t baseVertexLocation,
    uint32_t startInstanceLocation) {
    if (!recording || !valid || !deferredContext) {
        reject("DrawIndexedInstanced outside recording");
        return;
    }
    deferredContext->DrawIndexedInstanced(indexCountPerInstance, instanceCount,
        startIndexLocation, baseVertexLocation, startInstanceLocation);
}

#define PLUME_D3D11_REJECT0(method) \
    void D3D11CommandList::method() { reject(#method); }

void D3D11CommandList::dispatch(uint32_t, uint32_t, uint32_t) { reject("dispatch/compute"); }
void D3D11CommandList::traceRays(uint32_t, uint32_t, uint32_t, RenderBufferReference, const RenderShaderBindingGroupsInfo &) { reject("traceRays/ray tracing"); }
void D3D11CommandList::setPipeline(const RenderPipeline *) { reject("setPipeline (D3D11 pipeline binding not implemented)"); }
void D3D11CommandList::setComputePipelineLayout(const RenderPipelineLayout *) { reject("setComputePipelineLayout"); }
void D3D11CommandList::setComputePushConstants(uint32_t, const void *, uint32_t, uint32_t) { reject("setComputePushConstants"); }
void D3D11CommandList::setComputeDescriptorSet(RenderDescriptorSet *, uint32_t) { reject("setComputeDescriptorSet"); }
void D3D11CommandList::setGraphicsPipelineLayout(const RenderPipelineLayout *) { reject("setGraphicsPipelineLayout"); }
void D3D11CommandList::setGraphicsPushConstants(uint32_t, const void *, uint32_t, uint32_t) { reject("setGraphicsPushConstants"); }
void D3D11CommandList::setGraphicsDescriptorSet(RenderDescriptorSet *, uint32_t) { reject("setGraphicsDescriptorSet"); }
void D3D11CommandList::setGraphicsRootDescriptor(RenderBufferReference, uint32_t) { reject("setGraphicsRootDescriptor"); }
void D3D11CommandList::setRaytracingPipelineLayout(const RenderPipelineLayout *) { reject("setRaytracingPipelineLayout"); }
void D3D11CommandList::setRaytracingPushConstants(uint32_t, const void *, uint32_t, uint32_t) { reject("setRaytracingPushConstants"); }
void D3D11CommandList::setRaytracingDescriptorSet(RenderDescriptorSet *, uint32_t) { reject("setRaytracingDescriptorSet"); }
void D3D11CommandList::setIndexBuffer(const RenderIndexBufferView *) { reject("setIndexBuffer"); }
void D3D11CommandList::setVertexBuffers(uint32_t, const RenderVertexBufferView *, uint32_t, const RenderInputSlot *) { reject("setVertexBuffers"); }
void D3D11CommandList::setViewports(const RenderViewport *, uint32_t) { reject("setViewports"); }
void D3D11CommandList::setScissors(const RenderRect *, uint32_t) { reject("setScissors"); }
void D3D11CommandList::setFramebuffer(const RenderFramebuffer *) { reject("setFramebuffer"); }
void D3D11CommandList::setDepthBias(float, float, float) { reject("setDepthBias"); }
void D3D11CommandList::clearColor(uint32_t, RenderColor, const RenderRect *, uint32_t) { reject("clearColor"); }
void D3D11CommandList::clearDepthStencil(bool, bool, float, uint32_t, const RenderRect *, uint32_t) { reject("clearDepthStencil"); }
void D3D11CommandList::copyBufferRegion(RenderBufferReference, RenderBufferReference, uint64_t) { reject("copyBufferRegion"); }
void D3D11CommandList::copyTextureRegion(const RenderTextureCopyLocation &, const RenderTextureCopyLocation &, uint32_t, uint32_t, uint32_t, const RenderBox *) { reject("copyTextureRegion"); }
void D3D11CommandList::copyBuffer(const RenderBuffer *, const RenderBuffer *) { reject("copyBuffer"); }
void D3D11CommandList::copyTexture(const RenderTexture *, const RenderTexture *) { reject("copyTexture"); }
void D3D11CommandList::resolveTexture(const RenderTexture *, const RenderTexture *) { reject("resolveTexture"); }
void D3D11CommandList::resolveTextureRegion(const RenderTexture *, uint32_t, uint32_t, const RenderTexture *, const RenderRect *, RenderResolveMode) { reject("resolveTextureRegion"); }
void D3D11CommandList::buildBottomLevelAS(const RenderAccelerationStructure *, RenderBufferReference, const RenderBottomLevelASBuildInfo &) { reject("buildBottomLevelAS"); }
void D3D11CommandList::buildTopLevelAS(const RenderAccelerationStructure *, RenderBufferReference, RenderBufferReference, const RenderTopLevelASBuildInfo &) { reject("buildTopLevelAS"); }
void D3D11CommandList::discardTexture(const RenderTexture *) { reject("discardTexture (D3D12-only operation)"); }
void D3D11CommandList::resetQueryPool(const RenderQueryPool *, uint32_t, uint32_t) { reject("resetQueryPool"); }
void D3D11CommandList::writeTimestamp(const RenderQueryPool *, uint32_t) { reject("writeTimestamp"); }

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
    const RenderSwapChainDesc &) {
    reportError("createSwapChain rejected: D3D11 RenderSwapChain integration is not implemented.");
    return nullptr;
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
            std::find(signals.begin(), signals.begin() + static_cast<ptrdiff_t>(i), signals[i]) !=
                signals.begin() + static_cast<ptrdiff_t>(i)) {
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
