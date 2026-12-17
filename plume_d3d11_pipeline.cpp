// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#include "plume_d3d11_pipeline.h"

#include <algorithm>
#include <set>
#include <tuple>
#include <d3dcompiler.h>

namespace plume {
namespace {

DXGI_FORMAT pipelineDepthFormat(RenderFormat format) {
    switch (format) {
    case RenderFormat::D16_UNORM: return DXGI_FORMAT_D16_UNORM;
    case RenderFormat::D32_FLOAT: return DXGI_FORMAT_D32_FLOAT;
    case RenderFormat::D32_FLOAT_S8_UINT: return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}

D3D11_COMPARISON_FUNC comparison(RenderComparisonFunction value) {
    switch (value) {
    case RenderComparisonFunction::NEVER: return D3D11_COMPARISON_NEVER;
    case RenderComparisonFunction::LESS: return D3D11_COMPARISON_LESS;
    case RenderComparisonFunction::EQUAL: return D3D11_COMPARISON_EQUAL;
    case RenderComparisonFunction::LESS_EQUAL: return D3D11_COMPARISON_LESS_EQUAL;
    case RenderComparisonFunction::GREATER: return D3D11_COMPARISON_GREATER;
    case RenderComparisonFunction::NOT_EQUAL: return D3D11_COMPARISON_NOT_EQUAL;
    case RenderComparisonFunction::GREATER_EQUAL: return D3D11_COMPARISON_GREATER_EQUAL;
    case RenderComparisonFunction::ALWAYS: return D3D11_COMPARISON_ALWAYS;
    default: return D3D11_COMPARISON_NEVER;
    }
}

D3D11_STENCIL_OP stencilOp(RenderStencilOp value) {
    switch (value) {
    case RenderStencilOp::KEEP: return D3D11_STENCIL_OP_KEEP;
    case RenderStencilOp::ZERO: return D3D11_STENCIL_OP_ZERO;
    case RenderStencilOp::REPLACE: return D3D11_STENCIL_OP_REPLACE;
    case RenderStencilOp::INCREMENT_AND_CLAMP: return D3D11_STENCIL_OP_INCR_SAT;
    case RenderStencilOp::DECREMENT_AND_CLAMP: return D3D11_STENCIL_OP_DECR_SAT;
    case RenderStencilOp::INVERT: return D3D11_STENCIL_OP_INVERT;
    case RenderStencilOp::INCREMENT_AND_WRAP: return D3D11_STENCIL_OP_INCR;
    case RenderStencilOp::DECREMENT_AND_WRAP: return D3D11_STENCIL_OP_DECR;
    default: return D3D11_STENCIL_OP_KEEP;
    }
}

D3D11_BLEND blend(RenderBlend value) {
    switch (value) {
    case RenderBlend::ZERO: return D3D11_BLEND_ZERO;
    case RenderBlend::ONE: return D3D11_BLEND_ONE;
    case RenderBlend::SRC_COLOR: return D3D11_BLEND_SRC_COLOR;
    case RenderBlend::INV_SRC_COLOR: return D3D11_BLEND_INV_SRC_COLOR;
    case RenderBlend::SRC_ALPHA: return D3D11_BLEND_SRC_ALPHA;
    case RenderBlend::INV_SRC_ALPHA: return D3D11_BLEND_INV_SRC_ALPHA;
    case RenderBlend::DEST_ALPHA: return D3D11_BLEND_DEST_ALPHA;
    case RenderBlend::INV_DEST_ALPHA: return D3D11_BLEND_INV_DEST_ALPHA;
    case RenderBlend::DEST_COLOR: return D3D11_BLEND_DEST_COLOR;
    case RenderBlend::INV_DEST_COLOR: return D3D11_BLEND_INV_DEST_COLOR;
    case RenderBlend::SRC_ALPHA_SAT: return D3D11_BLEND_SRC_ALPHA_SAT;
    case RenderBlend::BLEND_FACTOR: return D3D11_BLEND_BLEND_FACTOR;
    case RenderBlend::INV_BLEND_FACTOR: return D3D11_BLEND_INV_BLEND_FACTOR;
    case RenderBlend::SRC1_COLOR: return D3D11_BLEND_SRC1_COLOR;
    case RenderBlend::INV_SRC1_COLOR: return D3D11_BLEND_INV_SRC1_COLOR;
    case RenderBlend::SRC1_ALPHA: return D3D11_BLEND_SRC1_ALPHA;
    case RenderBlend::INV_SRC1_ALPHA: return D3D11_BLEND_INV_SRC1_ALPHA;
    default: return D3D11_BLEND_ONE;
    }
}

D3D11_BLEND_OP blendOp(RenderBlendOperation value) {
    switch (value) {
    case RenderBlendOperation::ADD: return D3D11_BLEND_OP_ADD;
    case RenderBlendOperation::SUBTRACT: return D3D11_BLEND_OP_SUBTRACT;
    case RenderBlendOperation::REV_SUBTRACT: return D3D11_BLEND_OP_REV_SUBTRACT;
    case RenderBlendOperation::MIN: return D3D11_BLEND_OP_MIN;
    case RenderBlendOperation::MAX: return D3D11_BLEND_OP_MAX;
    default: return D3D11_BLEND_OP_ADD;
    }
}

D3D11_PRIMITIVE_TOPOLOGY topology(RenderPrimitiveTopology value) {
    switch (value) {
    case RenderPrimitiveTopology::POINT_LIST: return D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
    case RenderPrimitiveTopology::LINE_LIST: return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
    case RenderPrimitiveTopology::LINE_STRIP: return D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP;
    case RenderPrimitiveTopology::TRIANGLE_LIST: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    case RenderPrimitiveTopology::TRIANGLE_STRIP: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    default: return D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    }
}

void setStencilFace(D3D11_DEPTH_STENCILOP_DESC &dst, const RenderStencilFaceDesc &src) {
    dst.StencilFailOp = stencilOp(src.failOp);
    dst.StencilDepthFailOp = stencilOp(src.depthFailOp);
    dst.StencilPassOp = stencilOp(src.passOp);
    dst.StencilFunc = comparison(src.compareFunction);
}

} // namespace

D3D11PipelineLayout::D3D11PipelineLayout(const RenderPipelineLayoutDesc &desc) {
    if ((desc.pushConstantRangesCount && !desc.pushConstantRanges) ||
        (desc.rootDescriptorDescsCount && !desc.rootDescriptorDescs)) {
        error = "Pipeline layout contains a non-zero count with a null array.";
        return;
    }
    for (uint32_t i = 0; i < desc.pushConstantRangesCount; ++i) {
        const auto &range = desc.pushConstantRanges[i];
        if (!range.size || range.offset != 0 || (range.size & 3) ||
            range.binding >= D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT ||
            !(range.stageFlags & (RenderShaderStageFlag::VERTEX |
                                  RenderShaderStageFlag::GEOMETRY |
                                  RenderShaderStageFlag::PIXEL)) ||
            (range.stageFlags & ~(RenderShaderStageFlag::VERTEX |
                                  RenderShaderStageFlag::GEOMETRY |
                                  RenderShaderStageFlag::PIXEL))) {
            error = "D3D11 push-constant ranges require 4-byte alignment and graphics-only shader stages.";
            return;
        }
        pushConstantRanges.push_back(range);
    }
    for (uint32_t i = 0; i < desc.rootDescriptorDescsCount; ++i) {
        const auto &root = desc.rootDescriptorDescs[i];
        // XenosRecomp emits CBVs in space4; the SM5 DXBC transform removes
        // that space, so map it to D3D11's single CBV register namespace.
        if (root.type != RenderRootDescriptorType::CONSTANT_BUFFER ||
            (root.registerSpace != 0 && root.registerSpace != 4) ||
            root.shaderRegister >= D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT) {
            error = "D3D11 CBV root descriptors support logical register spaces 0 and 4.";
            return;
        }
        rootDescriptors.push_back(root);
        rootDescriptors.back().registerSpace = 0;
    }
    if (desc.descriptorSetDescsCount && !desc.descriptorSetDescs) {
        error = "Pipeline layout has descriptor-set count but no descriptor-set descriptions.";
        return;
    }
    for (uint32_t set = 0; set < desc.descriptorSetDescsCount; ++set) {
        const auto &setDesc = desc.descriptorSetDescs[set];
        if ((setDesc.descriptorRangesCount && !setDesc.descriptorRanges) ||
            (setDesc.lastRangeIsBoundless &&
             (!setDesc.descriptorRangesCount || !setDesc.boundlessRangeSize))) {
            error = "Pipeline layout contains an invalid boundless descriptor range.";
            return;
        }
        descriptorSetRanges.emplace_back();
        for (uint32_t range = 0; range < setDesc.descriptorRangesCount; ++range) {
            const auto &entry = setDesc.descriptorRanges[range];
            if (!entry.count || entry.type == RenderDescriptorRangeType::UNKNOWN ||
                entry.type == RenderDescriptorRangeType::ACCELERATION_STRUCTURE ||
                entry.type == RenderDescriptorRangeType::STRUCTURED_BUFFER ||
                entry.type == RenderDescriptorRangeType::READ_WRITE_STRUCTURED_BUFFER ||
                entry.type == RenderDescriptorRangeType::FORMATTED_BUFFER ||
                entry.type == RenderDescriptorRangeType::READ_WRITE_FORMATTED_BUFFER ||
                entry.type == RenderDescriptorRangeType::READ_WRITE_TEXTURE ||
                entry.type == RenderDescriptorRangeType::READ_WRITE_BYTE_ADDRESS_BUFFER) {
                error = "Pipeline layout contains a descriptor type not supported by D3D11 yet.";
                return;
            }
            descriptorSetRanges.back().push_back(entry);
        }
    }
    // DXBC shader model 5.0 has no register spaces. Reject aliases
    // within the same stage instead of silently overwriting bound resources.
    std::set<std::tuple<uint32_t, uint32_t, uint32_t>> occupied;
    auto reserveSlot = [&](uint32_t space, uint32_t slot, uint32_t stage) {
        return occupied.emplace(space, slot, stage).second;
    };
    for (uint32_t setIndex = 0; setIndex < descriptorSetRanges.size(); ++setIndex) {
        const auto &set = descriptorSetRanges[setIndex];
        const auto &setDesc = desc.descriptorSetDescs[setIndex];
        for (uint32_t rangeIndex = 0; rangeIndex < set.size(); ++rangeIndex) {
            const auto &range = set[rangeIndex];
            const bool isBoundlessRange = setDesc.lastRangeIsBoundless &&
                rangeIndex == set.size() - 1;
            const bool isSampler = range.type == RenderDescriptorRangeType::SAMPLER;
            const bool isConstant = range.type == RenderDescriptorRangeType::CONSTANT_BUFFER;
            const uint32_t category = isConstant ? 0u : isSampler ? 2u : 1u;
            if (isBoundlessRange && !isSampler &&
                range.type != RenderDescriptorRangeType::TEXTURE) {
                error = "D3D11 bindless emulation supports only texture and sampler descriptor arrays.";
                return;
            }
            const uint32_t physicalCount = isBoundlessRange
                ? std::min<uint32_t>(16u, setDesc.boundlessRangeSize)
                : range.count;
            uint32_t registerBase = range.binding;
            if (!isSampler && !isConstant && setIndex < 3)
                registerBase += setIndex * 16u;
            else if (!isSampler && !isConstant && isBoundlessRange) {
                error = "D3D11 bindless texture ranges are supported only in descriptor sets 0, 1 and 2.";
                return;
            }
            const uint32_t limit = category == 0 ? D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT :
                category == 1 ? D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT :
                                D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT;
            if (registerBase >= limit || physicalCount > limit - registerBase ||
                (isBoundlessRange && (isConstant || physicalCount != 16u))) {
                error = "Descriptor range exceeds the D3D11 physical shader-register window.";
                return;
            }
            for (uint32_t i = 0; i < physicalCount; ++i) {
                for (uint32_t stage : {1u, 2u, 4u}) {
                    if (!reserveSlot(category, registerBase + i, stage)) {
                        error = "Descriptor sets overlap D3D11 shader registers after register-space remapping.";
                        return;
                    }
                }
            }
        }
    }
    for (const auto &range : pushConstantRanges) {
        for (uint32_t stage : {1u, 2u, 4u}) {
            if ((range.stageFlags & stage) && !reserveSlot(0u, range.binding, stage)) {
                error = "Push-constant CBV overlaps another constant-buffer register.";
                return;
            }
        }
    }
    for (const auto &root : rootDescriptors) {
        for (uint32_t stage : {1u, 2u, 4u}) {
            if (!reserveSlot(0u, root.shaderRegister, stage)) {
                error = "Root CBV overlaps another constant-buffer register.";
                return;
            }
        }
    }
    valid = true;
}

D3D11GraphicsPipeline::D3D11GraphicsPipeline(
    D3D11DeviceContext *ctx, const RenderGraphicsPipelineDesc &desc)
    : context(ctx), pipelineLayout(dynamic_cast<const D3D11PipelineLayout *>(desc.pipelineLayout)), stencilReference(desc.stencilReference),
      topology(::plume::topology(desc.primitiveTopology)) {
    auto *layout = dynamic_cast<const D3D11PipelineLayout *>(desc.pipelineLayout);
    if (!context || !context->isValid() || !desc.vertexShader || !layout || !layout->valid ||
        desc.renderTargetCount > RenderGraphicsPipelineDesc::MaxRenderTargets ||
        (desc.inputSlotsCount && !desc.inputSlots) ||
        (desc.inputElementsCount && !desc.inputElements)) {
        error = "Invalid D3D11 graphics pipeline arguments.";
        return;
    }
    if (desc.logicOpEnabled ||
        desc.multisampling.sampleLocationsEnabled ||
        desc.cullMode == RenderCullMode::UNKNOWN ||
        desc.frontFace == RenderFrontFace::UNKNOWN ||
        desc.primitiveTopology == RenderPrimitiveTopology::TRIANGLE_FAN ||
        topology == D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED) {
        error = "Graphics pipeline requests a feature not supported by this D3D11 implementation.";
        return;
    }

    auto *vs = dynamic_cast<const D3D11Shader *>(desc.vertexShader);
    auto *gs = dynamic_cast<const D3D11Shader *>(desc.geometryShader);
    auto *ps = dynamic_cast<const D3D11Shader *>(desc.pixelShader);
    if (!vs || !vs->valid || (desc.geometryShader && (!gs || !gs->valid)) ||
        (desc.pixelShader && (!ps || !ps->valid))) {
        error = "Graphics pipeline shader stages must contain valid DXBC bytecode.";
        return;
    }

    // Movie rendering uses a compact SharedConstants layout with five
    // texture indices at byte 0 and five sampler indices at byte 64.
    // Detect it from DXBC reflection so the command list can remap those
    // descriptor tables without guessing from buffer contents.
    if (ps) {
        Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
        if (SUCCEEDED(D3DReflect(ps->bytecode.data(), ps->bytecode.size(),
                IID_ID3D11ShaderReflection,
                reinterpret_cast<void **>(reflection.GetAddressOf()))) && reflection) {
            auto *shared = reflection->GetConstantBufferByName("SharedConstants");
            if (shared) {
                auto *textureIndex = shared->GetVariableByName("Tex0_ResourceDescriptorIndex");
                auto *samplerIndex = shared->GetVariableByName("Tex0_SamplerDescriptorIndex");
                D3D11_SHADER_VARIABLE_DESC textureDesc = {};
                D3D11_SHADER_VARIABLE_DESC samplerDesc = {};
                usesMovieDescriptorLayout =
                    textureIndex && samplerIndex &&
                    SUCCEEDED(textureIndex->GetDesc(&textureDesc)) &&
                    SUCCEEDED(samplerIndex->GetDesc(&samplerDesc));
            }
        }
    }

    HRESULT hr = context->device->CreateVertexShader(
        vs->bytecode.data(), vs->bytecode.size(), nullptr, &vertexShader);
    if (FAILED(hr)) { error = "CreateVertexShader failed."; return; }
    if (gs) {
        hr = context->device->CreateGeometryShader(
            gs->bytecode.data(), gs->bytecode.size(), nullptr, &geometryShader);
        if (FAILED(hr)) { error = "CreateGeometryShader failed."; return; }
    }
    if (ps) {
        hr = context->device->CreatePixelShader(
            ps->bytecode.data(), ps->bytecode.size(), nullptr, &pixelShader);
        if (FAILED(hr)) { error = "CreatePixelShader failed."; return; }
    }

    for (uint32_t i = 0; i < desc.renderTargetCount; ++i) {
        if (D3D11ToDXGIFormat(desc.renderTargetFormat[i]) == DXGI_FORMAT_UNKNOWN) {
            error = "Graphics pipeline contains an unsupported render-target format.";
            return;
        }
    }
    if (desc.depthEnabled && desc.depthTargetFormat != RenderFormat::UNKNOWN &&
        pipelineDepthFormat(desc.depthTargetFormat) == DXGI_FORMAT_UNKNOWN) {
        error = "Graphics pipeline contains an unsupported depth format.";
        return;
    }

    if (desc.inputElementsCount) {
        std::vector<D3D11_INPUT_ELEMENT_DESC> elements;
        elements.reserve(desc.inputElementsCount);
        for (uint32_t i = 0; i < desc.inputElementsCount; ++i) {
            const auto &src = desc.inputElements[i];
            const DXGI_FORMAT format = D3D11ToDXGIFormat(src.format);
            if (!src.semanticName || format == DXGI_FORMAT_UNKNOWN) {
                error = "Input layout contains a null semantic or unsupported format.";
                return;
            }
            elements.push_back({src.semanticName, src.semanticIndex, format,
                src.slotIndex, src.alignedByteOffset, D3D11_INPUT_PER_VERTEX_DATA, 0});
            bool inputSlotFound = false;
            for (uint32_t j = 0; j < desc.inputSlotsCount; ++j) {
                if (desc.inputSlots[j].index == src.slotIndex) {
                    inputSlotFound = true;
                    if (desc.inputSlots[j].classification == RenderInputSlotClassification::PER_INSTANCE_DATA) {
                    elements.back().InputSlotClass = D3D11_INPUT_PER_INSTANCE_DATA;
                    elements.back().InstanceDataStepRate = 1;
                    }
                    break;
                }
            }
            if (!inputSlotFound) {
                error = "Input element references a missing input slot.";
                return;
            }
        }
        hr = context->device->CreateInputLayout(elements.data(),
            static_cast<UINT>(elements.size()), vs->bytecode.data(),
            vs->bytecode.size(), &inputLayout);
        if (FAILED(hr)) { error = "CreateInputLayout failed; DXBC input signature does not match."; return; }
    }
    if (desc.inputSlotsCount) inputSlots.assign(desc.inputSlots, desc.inputSlots + desc.inputSlotsCount);

    D3D11_RASTERIZER_DESC raster = {};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = desc.cullMode == RenderCullMode::FRONT ? D3D11_CULL_FRONT :
        desc.cullMode == RenderCullMode::BACK ? D3D11_CULL_BACK : D3D11_CULL_NONE;
    raster.FrontCounterClockwise = desc.frontFace == RenderFrontFace::COUNTER_CLOCKWISE;
    raster.DepthBias = desc.depthBias;
    raster.DepthBiasClamp = desc.depthBiasClamp;
    raster.SlopeScaledDepthBias = desc.slopeScaledDepthBias;
    raster.DepthClipEnable = desc.depthClipEnabled;
    // Scissor rectangles are dynamic command-list state in Plume; keep the
    // D3D11 scissor test enabled and seed a full-frame default on framebuffer bind.
    raster.ScissorEnable = TRUE;
    raster.MultisampleEnable = desc.multisampling.sampleCount > 1;
    raster.AntialiasedLineEnable = FALSE;
    rasterizerDesc = raster;
    dynamicDepthBiasEnabled = desc.dynamicDepthBiasEnabled;
    hr = context->device->CreateRasterizerState(&raster, &rasterizerState);
    if (FAILED(hr)) { error = "CreateRasterizerState failed."; return; }

    D3D11_BLEND_DESC blendDesc = {};
    blendDesc.AlphaToCoverageEnable = desc.alphaToCoverageEnabled;
    blendDesc.IndependentBlendEnable = TRUE;
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
        auto &target = blendDesc.RenderTarget[i];
        const RenderBlendDesc &src = desc.renderTargetBlend[i];
        target.BlendEnable = src.blendEnabled;
        target.SrcBlend = blend(src.srcBlend);
        target.DestBlend = blend(src.dstBlend);
        target.BlendOp = blendOp(src.blendOp);
        target.SrcBlendAlpha = blend(src.srcBlendAlpha);
        target.DestBlendAlpha = blend(src.dstBlendAlpha);
        target.BlendOpAlpha = blendOp(src.blendOpAlpha);
        target.RenderTargetWriteMask = src.renderTargetWriteMask;
    }
    hr = context->device->CreateBlendState(&blendDesc, &blendState);
    if (FAILED(hr)) { error = "CreateBlendState failed."; return; }

    D3D11_DEPTH_STENCIL_DESC depth = {};
    depth.DepthEnable = desc.depthEnabled;
    depth.DepthWriteMask = desc.depthWriteEnabled ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    depth.DepthFunc = comparison(desc.depthFunction);
    depth.StencilEnable = desc.stencilEnabled;
    depth.StencilReadMask = static_cast<UINT8>(desc.stencilReadMask);
    depth.StencilWriteMask = static_cast<UINT8>(desc.stencilWriteMask);
    setStencilFace(depth.FrontFace, desc.stencilFrontFace);
    setStencilFace(depth.BackFace, desc.stencilBackFace);
    hr = context->device->CreateDepthStencilState(&depth, &depthStencilState);
    if (FAILED(hr)) { error = "CreateDepthStencilState failed."; return; }

    valid = true;
}

void D3D11GraphicsPipeline::setName(const std::string &value) {
    name = value;
    auto set = [&](ID3D11DeviceChild *object) {
        if (object) object->SetPrivateData(WKPDID_D3DDebugObjectName,
            static_cast<UINT>(name.size()), name.data());
    };
    set(vertexShader.Get());
    set(geometryShader.Get());
    set(pixelShader.Get());
    set(inputLayout.Get());
    set(rasterizerState.Get());
    set(blendState.Get());
    set(depthStencilState.Get());
}

RenderPipelineProgram D3D11GraphicsPipeline::getProgram(const std::string &) const {
    return RenderPipelineProgram(0);
}

} // namespace plume
