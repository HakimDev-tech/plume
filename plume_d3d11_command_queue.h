// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#pragma once

#include "plume_d3d11_pipeline.h"
#include "plume_d3d11_device.h"
#include "plume_d3d11_sync.h"
#include "plume_render_interface.h"

#include <mutex>
#include <string>
#include <vector>

namespace plume {

struct D3D11CommandQueue;

struct D3D11CommandList final : RenderCommandList {
    D3D11CommandQueue *queue = nullptr;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> deferredContext;
    Microsoft::WRL::ComPtr<ID3D11CommandList> finishedCommands;
    bool recording = false;
    bool executable = false;
    bool valid = false;
    std::string error;
    const D3D11PipelineLayout *activeGraphicsPipelineLayout = nullptr;
    const D3D11GraphicsPipeline *activeGraphicsPipeline = nullptr;
    const D3D11Framebuffer *activeFramebuffer = nullptr;
    bool scissorRectSet = false;
    std::vector<Microsoft::WRL::ComPtr<ID3D11Buffer>> graphicsPushConstantBuffers;
    std::vector<std::vector<uint8_t>> graphicsPushConstantData;
    D3D11DescriptorSet *boundGraphicsDescriptorSets[4] = {};
    Microsoft::WRL::ComPtr<ID3D11Buffer> remappedSharedConstantBuffer;
    struct UploadBufferUse {
        D3D11Buffer *buffer = nullptr;
        uint64_t primaryVersion = ~uint64_t(0);
        std::vector<uint64_t> constantPageVersions;
    };
    std::vector<UploadBufferUse> uploadBuffers;

    explicit D3D11CommandList(D3D11CommandQueue *queue);
    ~D3D11CommandList() override = default;

    bool isValid() const noexcept { return valid; }
    bool isExecutable() const noexcept { return valid && executable && finishedCommands; }
    const std::string &getError() const noexcept { return error; }
    ID3D11CommandList *getNativeCommandList() const noexcept { return finishedCommands.Get(); }

    void begin() override;
    void end() override;
    void barriers(RenderBarrierStages stages, const RenderBufferBarrier *bufferBarriers, uint32_t bufferBarriersCount, const RenderTextureBarrier *textureBarriers, uint32_t textureBarriersCount) override;
    void dispatch(uint32_t threadGroupCountX, uint32_t threadGroupCountY, uint32_t threadGroupCountZ) override;
    void traceRays(uint32_t width, uint32_t height, uint32_t depth, RenderBufferReference shaderBindingTable, const RenderShaderBindingGroupsInfo &shaderBindingGroupsInfo) override;
    void drawInstanced(uint32_t vertexCountPerInstance, uint32_t instanceCount, uint32_t startVertexLocation, uint32_t startInstanceLocation) override;
    void drawIndexedInstanced(uint32_t indexCountPerInstance, uint32_t instanceCount, uint32_t startIndexLocation, int32_t baseVertexLocation, uint32_t startInstanceLocation) override;
    void setPipeline(const RenderPipeline *pipeline) override;
    void setComputePipelineLayout(const RenderPipelineLayout *pipelineLayout) override;
    void setComputePushConstants(uint32_t rangeIndex, const void *data, uint32_t offset = 0, uint32_t size = 0) override;
    void setComputeDescriptorSet(RenderDescriptorSet *descriptorSet, uint32_t setIndex) override;
    void setGraphicsPipelineLayout(const RenderPipelineLayout *pipelineLayout) override;
    void setGraphicsPushConstants(uint32_t rangeIndex, const void *data, uint32_t offset = 0, uint32_t size = 0) override;
    void setGraphicsDescriptorSet(RenderDescriptorSet *descriptorSet, uint32_t setIndex) override;
    void setGraphicsRootDescriptor(RenderBufferReference bufferReference, uint32_t rootDescriptorIndex) override;
    void setRaytracingPipelineLayout(const RenderPipelineLayout *pipelineLayout) override;
    void setRaytracingPushConstants(uint32_t rangeIndex, const void *data, uint32_t offset = 0, uint32_t size = 0) override;
    void setRaytracingDescriptorSet(RenderDescriptorSet *descriptorSet, uint32_t setIndex) override;
    void setIndexBuffer(const RenderIndexBufferView *view) override;
    void setVertexBuffers(uint32_t startSlot, const RenderVertexBufferView *views, uint32_t viewCount, const RenderInputSlot *inputSlots) override;
    void setViewports(const RenderViewport *viewports, uint32_t count) override;
    void setScissors(const RenderRect *scissorRects, uint32_t count) override;
    void setFramebuffer(const RenderFramebuffer *framebuffer) override;
    void setDepthBias(float depthBias, float depthBiasClamp, float slopeScaledDepthBias) override;
    void clearColor(uint32_t attachmentIndex = 0, RenderColor colorValue = RenderColor(), const RenderRect *clearRects = nullptr, uint32_t clearRectsCount = 0) override;
    void clearDepthStencil(bool clearDepth = true, bool clearStencil = true, float depthValue = 1.0f, uint32_t stencilValue = 0, const RenderRect *clearRects = nullptr, uint32_t clearRectsCount = 0) override;
    void copyBufferRegion(RenderBufferReference dstBuffer, RenderBufferReference srcBuffer, uint64_t size) override;
    void copyTextureRegion(const RenderTextureCopyLocation &dstLocation, const RenderTextureCopyLocation &srcLocation, uint32_t dstX = 0, uint32_t dstY = 0, uint32_t dstZ = 0, const RenderBox *srcBox = nullptr) override;
    void copyBuffer(const RenderBuffer *dstBuffer, const RenderBuffer *srcBuffer) override;
    void copyTexture(const RenderTexture *dstTexture, const RenderTexture *srcTexture) override;
    void resolveTexture(const RenderTexture *dstTexture, const RenderTexture *srcTexture) override;
    void resolveTextureRegion(const RenderTexture *dstTexture, uint32_t dstX, uint32_t dstY, const RenderTexture *srcTexture, const RenderRect *srcRect = nullptr, RenderResolveMode resolveMode = RenderResolveMode::AVERAGE) override;
    void buildBottomLevelAS(const RenderAccelerationStructure *dstAccelerationStructure, RenderBufferReference scratchBuffer, const RenderBottomLevelASBuildInfo &buildInfo) override;
    void buildTopLevelAS(const RenderAccelerationStructure *dstAccelerationStructure, RenderBufferReference scratchBuffer, RenderBufferReference instancesBuffer, const RenderTopLevelASBuildInfo &buildInfo) override;
    void discardTexture(const RenderTexture *texture) override;
    void resetQueryPool(const RenderQueryPool *queryPool, uint32_t queryFirstIndex, uint32_t queryCount) override;
    void writeTimestamp(const RenderQueryPool *queryPool, uint32_t queryIndex) override;

private:
    void reject(const std::string &operation) noexcept;
    bool trackUploadBuffer(const D3D11Buffer *buffer);
    bool trackConstantPage(const D3D11Buffer *buffer, uint32_t pageIndex);
};

struct D3D11CommandQueue final : RenderCommandQueue {
    D3D11DeviceContext *deviceContext = nullptr;
    RenderCommandListType type = RenderCommandListType::UNKNOWN;
    bool valid = false;
    std::string error;

    D3D11CommandQueue(D3D11DeviceContext *deviceContext, RenderCommandListType type);
    ~D3D11CommandQueue() override = default;

    bool isValid() const noexcept { return valid; }
    const std::string &getError() const noexcept { return error; }

    std::unique_ptr<RenderCommandList> createCommandList() override;
    std::unique_ptr<RenderSwapChain> createSwapChain(const RenderSwapChainDesc &desc) override;
    void executeCommandLists(const RenderCommandList **commandLists, uint32_t commandListCount, RenderCommandSemaphore **waitSemaphores = nullptr, uint32_t waitSemaphoreCount = 0, RenderCommandSemaphore **signalSemaphores = nullptr, uint32_t signalSemaphoreCount = 0, RenderCommandFence *signalFence = nullptr) override;
    void waitForCommandFence(RenderCommandFence *fence) override;
};

} // namespace plume
