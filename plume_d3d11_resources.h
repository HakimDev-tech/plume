// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#pragma once

#include "plume_d3d11_device.h"
#include "plume_render_interface.h"

#include <string>
#include <vector>

namespace plume {

DXGI_FORMAT D3D11ToDXGIFormat(RenderFormat format) noexcept;

struct D3D11Buffer final : RenderBuffer {
    D3D11DeviceContext *context = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Buffer> resource;
    std::vector<Microsoft::WRL::ComPtr<ID3D11Buffer>> constantPages;
    RenderBufferDesc desc;
    // CPU mirror for upload buffers; needed by D3D11 UpdateSubresource uploads.
    std::vector<uint8_t> uploadData;
    bool uploadMapped = false;
    uint64_t uploadVersion = 0;
    std::unique_lock<std::mutex> readbackMapLock;
    bool valid = false;
    std::string error;

    D3D11Buffer(D3D11DeviceContext *context, const RenderBufferDesc &desc,
                const void *initialData = nullptr);
    void *map(uint32_t subresource = 0, const RenderRange *readRange = nullptr) override;
    bool flushUploadData(ID3D11DeviceContext *recordingContext = nullptr) noexcept;
    bool flushConstantPage(uint32_t pageIndex,
                           ID3D11DeviceContext *recordingContext = nullptr) noexcept;
    ID3D11Buffer *getConstantPage(uint64_t offset, UINT &firstConstant,
                                  UINT &numConstants, uint32_t &pageIndex) noexcept;
    void unmap(uint32_t subresource = 0, const RenderRange *writtenRange = nullptr) override;
    std::unique_ptr<RenderBufferFormattedView> createBufferFormattedView(RenderFormat format) override;
    void setName(const std::string &name) override;
    uint64_t getDeviceAddress() const override { return 0; }
};

struct D3D11Texture final : RenderTexture {
    D3D11DeviceContext *context = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Resource> resource;
    Microsoft::WRL::ComPtr<ID3D11Texture1D> texture1D;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture2D;
    Microsoft::WRL::ComPtr<ID3D11Texture3D> texture3D;
    RenderTextureDesc desc;
    bool valid = false;
    std::string error;

    D3D11Texture(D3D11DeviceContext *context, const RenderTextureDesc &desc);
    D3D11Texture(D3D11DeviceContext *context, ID3D11Texture2D *externalTexture, RenderFormat format);
    std::unique_ptr<RenderTextureView> createTextureView(const RenderTextureViewDesc &desc) const override;
    void setName(const std::string &name) override;
};

struct D3D11TextureView final : RenderTextureView {
    const D3D11Texture *texture = nullptr;
    RenderTextureViewDesc desc;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> dsv;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> uav;
    bool valid = false;
    std::string error;

    D3D11TextureView(const D3D11Texture *texture, const RenderTextureViewDesc &desc);
};

struct D3D11Framebuffer final : RenderFramebuffer {
    D3D11DeviceContext *context = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<Microsoft::WRL::ComPtr<ID3D11RenderTargetView>> colorViews;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depthView;
    bool depthReadOnly = false;
    RenderFormat depthFormat = RenderFormat::UNKNOWN;
    bool valid = false;
    std::string error;

    D3D11Framebuffer(D3D11DeviceContext *context, const RenderFramebufferDesc &desc);
    uint32_t getWidth() const override { return width; }
    uint32_t getHeight() const override { return height; }
};

struct D3D11Sampler final : RenderSampler {
    D3D11DeviceContext *context = nullptr;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> state;
    bool valid = false;
    std::string error;
    explicit D3D11Sampler(D3D11DeviceContext *context, const RenderSamplerDesc &desc);
};

struct D3D11DescriptorSet final : RenderDescriptorSet {
    D3D11DeviceContext *context = nullptr;
    struct Entry {
        RenderDescriptorRangeType type = RenderDescriptorRangeType::UNKNOWN;
        UINT slot = 0;
        UINT numConstants = 0;
        bool fullBufferRange = false;
        bool assigned = false;
        Microsoft::WRL::ComPtr<ID3D11Buffer> constantBuffer;
        const D3D11Buffer *sourceBuffer = nullptr;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> shaderResource;
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> unorderedAccess;
        Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler;
    };
    std::vector<RenderDescriptorRange> ranges;
    std::vector<Entry> entries;
    bool boundless = false;
    uint32_t boundlessRangeSize = 0;
    bool valid = false;
    std::string error;

    D3D11DescriptorSet(D3D11DeviceContext *context, const RenderDescriptorSetDesc &desc);
    void setBuffer(uint32_t descriptorIndex, const RenderBuffer *buffer, uint64_t bufferSize = 0,
                   const RenderBufferStructuredView *structuredView = nullptr,
                   const RenderBufferFormattedView *formattedView = nullptr) override;
    void setTexture(uint32_t descriptorIndex, const RenderTexture *texture,
                    RenderTextureLayout textureLayout,
                    const RenderTextureView *textureView = nullptr) override;
    void setSampler(uint32_t descriptorIndex, const RenderSampler *sampler) override;
    void setAccelerationStructure(uint32_t descriptorIndex,
                                  const RenderAccelerationStructure *accelerationStructure) override;
};

struct D3D11Shader final : RenderShader {
    std::vector<uint8_t> bytecode;
    std::string entryPointName;
    bool valid = false;
    std::string error;

    D3D11Shader(const void *data, uint64_t size, const char *entryPointName,
                RenderShaderFormat format);
    void setName(const std::string &name) override;
};

} // namespace plume
