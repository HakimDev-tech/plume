// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#pragma once

#include "plume_d3d11_command_queue.h"

namespace plume {

struct D3D11RenderDevice final : RenderDevice {
    D3D11DeviceContext context;
    RenderDeviceCapabilities capabilities;
    RenderDeviceDescription description;
    bool valid = false;
    std::string error;

    explicit D3D11RenderDevice(const std::string &preferredDeviceName = {},
                               bool allowWarp = false);

    std::unique_ptr<RenderDescriptorSet> createDescriptorSet(const RenderDescriptorSetDesc &desc) override;
    std::unique_ptr<RenderShader> createShader(const void *data, uint64_t size,
        const char *entryPointName, RenderShaderFormat format) override;
    std::unique_ptr<RenderSampler> createSampler(const RenderSamplerDesc &desc) override;
    std::unique_ptr<RenderPipeline> createComputePipeline(const RenderComputePipelineDesc &desc) override;
    std::unique_ptr<RenderPipeline> createGraphicsPipeline(const RenderGraphicsPipelineDesc &desc) override;
    std::unique_ptr<RenderPipeline> createRaytracingPipeline(const RenderRaytracingPipelineDesc &desc,
        const RenderPipeline *previousPipeline) override;
    std::unique_ptr<RenderCommandQueue> createCommandQueue(RenderCommandListType type) override;
    std::unique_ptr<RenderBuffer> createBuffer(const RenderBufferDesc &desc) override;
    std::unique_ptr<RenderTexture> createTexture(const RenderTextureDesc &desc) override;
    std::unique_ptr<RenderAccelerationStructure> createAccelerationStructure(
        const RenderAccelerationStructureDesc &desc) override;
    std::unique_ptr<RenderPool> createPool(const RenderPoolDesc &desc) override;
    std::unique_ptr<RenderPipelineLayout> createPipelineLayout(const RenderPipelineLayoutDesc &desc) override;
    std::unique_ptr<RenderCommandFence> createCommandFence() override;
    std::unique_ptr<RenderCommandSemaphore> createCommandSemaphore() override;
    std::unique_ptr<RenderFramebuffer> createFramebuffer(const RenderFramebufferDesc &desc) override;
    std::unique_ptr<RenderQueryPool> createQueryPool(uint32_t queryCount) override;
    void setBottomLevelASBuildInfo(RenderBottomLevelASBuildInfo &buildInfo,
        const RenderBottomLevelASMesh *meshes, uint32_t meshCount,
        bool preferFastBuild = true, bool preferFastTrace = false) override;
    void setTopLevelASBuildInfo(RenderTopLevelASBuildInfo &buildInfo,
        const RenderTopLevelASInstance *instances, uint32_t instanceCount,
        bool preferFastBuild = true, bool preferFastTrace = false) override;
    void setShaderBindingTableInfo(RenderShaderBindingTableInfo &tableInfo,
        const RenderShaderBindingGroups &groups, const RenderPipeline *pipeline,
        RenderDescriptorSet **descriptorSets, uint32_t descriptorSetCount) override;
    const RenderDeviceCapabilities &getCapabilities() const override;
    const RenderDeviceDescription &getDescription() const override;
    RenderSampleCounts getSampleCountsSupported(RenderFormat format) const override;
    bool beginCapture() override;
    bool endCapture() override;
};

struct D3D11RenderInterface final : RenderInterface {
    RenderInterfaceCapabilities capabilities;
    std::vector<std::string> deviceNames;
    bool allowWarp = false;
    bool valid = false;

    explicit D3D11RenderInterface(bool allowWarp = false);
    std::unique_ptr<RenderDevice> createDevice(const std::string &preferredDeviceName = "") override;
    const std::vector<std::string> &getDeviceNames() const override;
    const RenderInterfaceCapabilities &getCapabilities() const override;
};

} // namespace plume
