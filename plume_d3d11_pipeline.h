// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#pragma once

#include "plume_d3d11_resources.h"

#include <map>
#include <mutex>
#include <tuple>

namespace plume {

struct D3D11PipelineLayout final : RenderPipelineLayout {
    std::vector<RenderPushConstantRange> pushConstantRanges;
    std::vector<RenderRootDescriptorDesc> rootDescriptors;
    std::vector<std::vector<RenderDescriptorRange>> descriptorSetRanges;
    bool valid = false;
    std::string error;

    explicit D3D11PipelineLayout(const RenderPipelineLayoutDesc &desc);
};

struct D3D11GraphicsPipeline final : RenderPipeline {
    D3D11DeviceContext *context = nullptr;
    const D3D11PipelineLayout *pipelineLayout = nullptr;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader;
    Microsoft::WRL::ComPtr<ID3D11GeometryShader> geometryShader;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixelShader;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> inputLayout;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rasterizerState;
    D3D11_RASTERIZER_DESC rasterizerDesc = {};
    bool dynamicDepthBiasEnabled = false;
    mutable std::mutex rasterizerStateMutex;
    mutable std::map<std::tuple<INT, float, float>,
        Microsoft::WRL::ComPtr<ID3D11RasterizerState>> dynamicRasterizerStates;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blendState;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depthStencilState;
    std::vector<RenderInputSlot> inputSlots;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    UINT stencilReference = 0;
    bool usesMovieDescriptorLayout = false;
    bool valid = false;
    std::string error;
    std::string name;

    D3D11GraphicsPipeline(D3D11DeviceContext *context, const RenderGraphicsPipelineDesc &desc);
    void setName(const std::string &name) override;
    RenderPipelineProgram getProgram(const std::string &name) const override;
};

} // namespace plume
