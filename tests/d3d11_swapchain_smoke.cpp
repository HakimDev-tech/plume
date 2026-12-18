// Standalone D3D11 WARP smoke test: offscreen render target + timestamp queries.
// A desktop HWND/DXGI swapchain is intentionally tested separately because
// hosted Windows CI runners do not guarantee an interactive desktop session.
#include "plume_d3d11_render_device.h"
#include "plume_d3d11_command_queue.h"

#include <cstdio>
#include <array>
#include <vector>
#include <cmath>
#include <cstring>
#include <string>
#include <d3dcompiler.h>

using namespace plume;

static int fail(int code, const char *stage) {
    std::fprintf(stderr, "D3D11 WARP smoke failure %d: %s\\n", code, stage);
    std::fflush(stderr);
    return code;
}

static bool runGraphicsPipelineSmoke(RenderDevice *device,
                                    RenderCommandQueue *queue,
                                    RenderCommandFence *fence) {
    static const char *shaderSource = R"(
        struct VSInput { float2 position : POSITION; };
        struct VSOutput { float4 position : SV_Position; };
        VSOutput VSMain(VSInput input) {
            VSOutput output;
            output.position = float4(input.position, 0.0f, 1.0f);
            return output;
        }
        float4 PSMain() : SV_Target0 {
            return float4(0.25f, 0.5f, 0.75f, 1.0f);
        }
    )";

    Microsoft::WRL::ComPtr<ID3DBlob> vertexBytecode;
    Microsoft::WRL::ComPtr<ID3DBlob> pixelBytecode;
    Microsoft::WRL::ComPtr<ID3DBlob> compileErrors;
    HRESULT hr = D3DCompile(shaderSource, std::strlen(shaderSource),
        "plume_d3d11_smoke.hlsl", nullptr, nullptr, "VSMain", "vs_5_0",
        D3DCOMPILE_ENABLE_STRICTNESS, 0, &vertexBytecode, &compileErrors);
    if (FAILED(hr) || !vertexBytecode) {
        if (compileErrors) std::fprintf(stderr, "D3D11 smoke VS compile: %s\n",
            static_cast<const char *>(compileErrors->GetBufferPointer()));
        return false;
    }
    compileErrors.Reset();
    hr = D3DCompile(shaderSource, std::strlen(shaderSource),
        "plume_d3d11_smoke.hlsl", nullptr, nullptr, "PSMain", "ps_5_0",
        D3DCOMPILE_ENABLE_STRICTNESS, 0, &pixelBytecode, &compileErrors);
    if (FAILED(hr) || !pixelBytecode) {
        if (compileErrors) std::fprintf(stderr, "D3D11 smoke PS compile: %s\n",
            static_cast<const char *>(compileErrors->GetBufferPointer()));
        return false;
    }

    auto vertexShader = device->createShader(vertexBytecode->GetBufferPointer(),
        vertexBytecode->GetBufferSize(), "VSMain", RenderShaderFormat::DXBC);
    auto pixelShader = device->createShader(pixelBytecode->GetBufferPointer(),
        pixelBytecode->GetBufferSize(), "PSMain", RenderShaderFormat::DXBC);
    auto target = device->createTexture(RenderTextureDesc::ColorTarget(
        64, 64, RenderFormat::R8G8B8A8_UNORM));
    auto depthTarget = device->createTexture(RenderTextureDesc::DepthTarget(
        64, 64, RenderFormat::D32_FLOAT));
    if (!vertexShader || !pixelShader || !target || !depthTarget) return false;

    const RenderTexture *attachments[] = { target.get() };
    auto framebuffer = device->createFramebuffer(
        RenderFramebufferDesc(attachments, 1, depthTarget.get()));
    auto layout = device->createPipelineLayout(RenderPipelineLayoutDesc());
    if (!framebuffer || !layout) return false;

    RenderInputSlot inputSlot(0, sizeof(float) * 2);
    RenderInputElement inputElement("POSITION", 0, 0,
        RenderFormat::R32G32_FLOAT, 0, 0);
    RenderGraphicsPipelineDesc pipelineDesc;
    pipelineDesc.pipelineLayout = layout.get();
    pipelineDesc.vertexShader = vertexShader.get();
    pipelineDesc.pixelShader = pixelShader.get();
    pipelineDesc.renderTargetCount = 1;
    pipelineDesc.renderTargetFormat[0] = RenderFormat::R8G8B8A8_UNORM;
    pipelineDesc.depthEnabled = true;
    pipelineDesc.depthWriteEnabled = true;
    pipelineDesc.depthFunction = RenderComparisonFunction::LESS_EQUAL;
    pipelineDesc.depthTargetFormat = RenderFormat::D32_FLOAT;
    pipelineDesc.inputSlots = &inputSlot;
    pipelineDesc.inputSlotsCount = 1;
    pipelineDesc.inputElements = &inputElement;
    pipelineDesc.inputElementsCount = 1;
    auto pipeline = device->createGraphicsPipeline(pipelineDesc);
    if (!pipeline) return false;

    constexpr float vertices[] = {
        -0.75f, -0.75f,
         0.00f,  0.75f,
         0.75f, -0.75f
    };
    auto vertexBuffer = device->createBuffer(RenderBufferDesc::UploadBuffer(
        sizeof(vertices), RenderBufferFlag::VERTEX));
    if (!vertexBuffer) return false;
    void *mapped = vertexBuffer->map();
    if (!mapped) return false;
    std::memcpy(mapped, vertices, sizeof(vertices));
    vertexBuffer->unmap();

    auto commands = queue->createCommandList();
    if (!commands) return false;
    commands->begin();
    commands->setFramebuffer(framebuffer.get());
    commands->clearColor(0, RenderColor(0.0f, 0.0f, 0.0f, 1.0f));
    commands->clearDepth(true, 1.0f);
    commands->setViewports(RenderViewport(0.0f, 0.0f, 64.0f, 64.0f));
    commands->setGraphicsPipelineLayout(layout.get());
    commands->setPipeline(pipeline.get());
    const RenderVertexBufferView vertexView(vertexBuffer->at(0), sizeof(vertices));
    commands->setVertexBuffers(0, &vertexView, 1, &inputSlot);
    commands->drawInstanced(3, 1, 0, 0);
    commands->end();

    auto *native = dynamic_cast<D3D11CommandList *>(commands.get());
    if (!native || !native->isExecutable()) {
        std::fprintf(stderr, "Graphics pipeline smoke: %s\n",
            native ? native->getError().c_str() : "command-list type mismatch");
        return false;
    }
    const RenderCommandList *list = commands.get();
    queue->executeCommandLists(&list, 1, nullptr, 0, nullptr, 0, fence);
    queue->waitForCommandFence(fence);

    // Read the rendered target back through a native staging texture. This
    // verifies pixel output, not merely successful command-list submission.
    auto *nativeDevice = dynamic_cast<D3D11RenderDevice *>(device);
    auto *nativeTarget = dynamic_cast<D3D11Texture *>(target.get());
    if (!nativeDevice || !nativeTarget || !nativeTarget->texture2D) return false;
    D3D11_TEXTURE2D_DESC stagingDesc = {};
    nativeTarget->texture2D->GetDesc(&stagingDesc);
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stagingDesc.MiscFlags = 0;
    stagingDesc.SampleDesc.Count = 1;
    stagingDesc.SampleDesc.Quality = 0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> stagingTexture;
    {
        std::lock_guard<std::mutex> lock(nativeDevice->context.immediateContextMutex);
        if (FAILED(nativeDevice->context.device->CreateTexture2D(
                &stagingDesc, nullptr, &stagingTexture))) return false;
        nativeDevice->context.immediateContext->CopyResource(
            stagingTexture.Get(), nativeTarget->texture2D.Get());
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(nativeDevice->context.immediateContext->Map(
                stagingTexture.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
        const auto *pixel = static_cast<const uint8_t *>(mapped.pData) +
            (32u * mapped.RowPitch) + (32u * 4u);
        const uint8_t red = pixel[0], green = pixel[1];
        const uint8_t blue = pixel[2], alpha = pixel[3];
        const bool pixelMatches =
            std::abs(static_cast<int>(red) - 64) <= 2 &&
            std::abs(static_cast<int>(green) - 128) <= 2 &&
            std::abs(static_cast<int>(blue) - 191) <= 2 &&
            alpha >= 253;
        nativeDevice->context.immediateContext->Unmap(stagingTexture.Get(), 0);
        if (!pixelMatches) {
            std::fprintf(stderr,
                "Graphics pipeline smoke: center pixel mismatch (got %u,%u,%u,%u)\\n",
                red, green, blue, alpha);
            return false;
        }
    }
    return true;
}

static bool runBindlessRemapSmoke(RenderDevice *device,
                                  RenderCommandQueue *queue,
                                  RenderCommandFence *fence,
                                  RenderQueryPool *timestamps) {
    RenderDescriptorRange textureRange(
        RenderDescriptorRangeType::TEXTURE, 0, 16);
    RenderDescriptorRange samplerRange(
        RenderDescriptorRangeType::SAMPLER, 0, 16);
    RenderDescriptorSetDesc textureSetDesc(&textureRange, 1, true, 65536);
    RenderDescriptorSetDesc samplerSetDesc(&samplerRange, 1, true, 1024);
    RenderDescriptorSetDesc mainSets[] = {
        textureSetDesc, textureSetDesc, textureSetDesc, samplerSetDesc
    };
    RenderRootDescriptorDesc roots[] = {
        RenderRootDescriptorDesc(0, 4, RenderRootDescriptorType::CONSTANT_BUFFER),
        RenderRootDescriptorDesc(1, 4, RenderRootDescriptorType::CONSTANT_BUFFER),
        RenderRootDescriptorDesc(2, 4, RenderRootDescriptorType::CONSTANT_BUFFER)
    };
    RenderPushConstantRange copyPush(3, 0, 0, 4, RenderShaderStageFlag::PIXEL);
    RenderPipelineLayoutDesc mainLayoutDesc(&copyPush, 1, mainSets, 4);
    mainLayoutDesc.rootDescriptorDescs = roots;
    mainLayoutDesc.rootDescriptorDescsCount = 3;
    auto mainLayout = device->createPipelineLayout(mainLayoutDesc);
    RenderDescriptorSetDesc uiSets[] = { textureSetDesc, samplerSetDesc };
    RenderPushConstantRange uiPush(0, 0, 0, 40, RenderShaderStageFlag::PIXEL);
    RenderPipelineLayoutDesc uiLayoutDesc(&uiPush, 1, uiSets, 2);
    auto uiLayout = device->createPipelineLayout(uiLayoutDesc);
    auto textures2D = device->createDescriptorSet(textureSetDesc);
    auto textures3D = device->createDescriptorSet(textureSetDesc);
    auto texturesCube = device->createDescriptorSet(textureSetDesc);
    auto samplers = device->createDescriptorSet(samplerSetDesc);
    auto replacementSamplers = device->createDescriptorSet(samplerSetDesc);
    auto texture2D = device->createTexture(RenderTextureDesc::ColorTarget(
        4, 4, RenderFormat::R8G8B8A8_UNORM,
        RenderMultisampling(RenderSampleCount::COUNT_4)));
    auto texture3D = device->createTexture(RenderTextureDesc::Texture3D(
        4, 4, 4, 1, RenderFormat::R8G8B8A8_UNORM));
    auto textureCube = device->createTexture(RenderTextureDesc::Texture(
        RenderTextureDimension::TEXTURE_2D, 4, 4, 1, 1, 6,
        RenderFormat::R8G8B8A8_UNORM, RenderTextureFlag::CUBE));
    auto cubeView = textureCube
        ? textureCube->createTextureView(
            RenderTextureViewDesc::TextureCube(RenderFormat::R8G8B8A8_UNORM))
        : nullptr;
    auto sampler = device->createSampler(RenderSamplerDesc());
    auto upload = device->createBuffer(RenderBufferDesc::UploadBuffer(
        65536, RenderBufferFlag::CONSTANT |
               RenderBufferFlag::VERTEX | RenderBufferFlag::INDEX));
    if (!mainLayout || !uiLayout || !textures2D || !textures3D ||
        !texturesCube || !samplers || !replacementSamplers || !texture2D || !texture3D ||
        !textureCube || !cubeView || !sampler || !upload) return false;

    // Exercise the exact MSAA resolve binding shape: a Texture2DMS SRV is
    // selected by logical descriptor index, remapped to t0, and sampled.
    static const char *msaaShaderSource = R"(
        struct VSOutput { float4 position : SV_Position; };
        VSOutput VSMain(uint vertexId : SV_VertexID) {
            const float2 positions[3] = {
                float2(-1.0f, -1.0f),
                float2(-1.0f,  3.0f),
                float2( 3.0f, -1.0f)
            };
            VSOutput output;
            output.position = float4(positions[vertexId], 0.0f, 1.0f);
            return output;
        }
        Texture2DMS<float4, 4> g_MsaaSource : register(t0);
        float4 PSMain(float4 position : SV_Position) : SV_Target0 {
            return g_MsaaSource.Load(int2(position.xy), 0);
        }
    )";
    Microsoft::WRL::ComPtr<ID3DBlob> msaaVertexBytecode;
    Microsoft::WRL::ComPtr<ID3DBlob> msaaPixelBytecode;
    Microsoft::WRL::ComPtr<ID3DBlob> msaaCompileErrors;
    HRESULT msaaHr = D3DCompile(msaaShaderSource, std::strlen(msaaShaderSource),
        "plume_d3d11_msaa_remap.hlsl", nullptr, nullptr, "VSMain", "vs_5_0",
        D3DCOMPILE_ENABLE_STRICTNESS, 0, &msaaVertexBytecode, &msaaCompileErrors);
    if (FAILED(msaaHr) || !msaaVertexBytecode) {
        if (msaaCompileErrors) std::fprintf(stderr, "MSAA remap VS compile: %s\\n",
            static_cast<const char *>(msaaCompileErrors->GetBufferPointer()));
        return false;
    }
    msaaCompileErrors.Reset();
    msaaHr = D3DCompile(msaaShaderSource, std::strlen(msaaShaderSource),
        "plume_d3d11_msaa_remap.hlsl", nullptr, nullptr, "PSMain", "ps_5_0",
        D3DCOMPILE_ENABLE_STRICTNESS, 0, &msaaPixelBytecode, &msaaCompileErrors);
    if (FAILED(msaaHr) || !msaaPixelBytecode) {
        if (msaaCompileErrors) std::fprintf(stderr, "MSAA remap PS compile: %s\\n",
            static_cast<const char *>(msaaCompileErrors->GetBufferPointer()));
        return false;
    }
    auto msaaVertexShader = device->createShader(msaaVertexBytecode->GetBufferPointer(),
        msaaVertexBytecode->GetBufferSize(), "VSMain", RenderShaderFormat::DXBC);
    auto msaaPixelShader = device->createShader(msaaPixelBytecode->GetBufferPointer(),
        msaaPixelBytecode->GetBufferSize(), "PSMain", RenderShaderFormat::DXBC);
    auto msaaTarget = device->createTexture(RenderTextureDesc::ColorTarget(
        4, 4, RenderFormat::R8G8B8A8_UNORM));
    const RenderTexture *msaaSourceAttachment[] = { texture2D.get() };
    const RenderTexture *msaaTargetAttachment[] = { msaaTarget.get() };
    auto msaaSourceFramebuffer = device->createFramebuffer(
        RenderFramebufferDesc(msaaSourceAttachment, 1));
    auto msaaTargetFramebuffer = msaaTarget
        ? device->createFramebuffer(RenderFramebufferDesc(msaaTargetAttachment, 1))
        : nullptr;
    RenderGraphicsPipelineDesc msaaPipelineDesc;
    msaaPipelineDesc.pipelineLayout = mainLayout.get();
    msaaPipelineDesc.vertexShader = msaaVertexShader.get();
    msaaPipelineDesc.pixelShader = msaaPixelShader.get();
    msaaPipelineDesc.renderTargetCount = 1;
    msaaPipelineDesc.renderTargetFormat[0] = RenderFormat::R8G8B8A8_UNORM;
    msaaPipelineDesc.dynamicDepthBiasEnabled = true;
    auto msaaPipeline = device->createGraphicsPipeline(msaaPipelineDesc);
    RenderGraphicsPipelineDesc uiPipelineDesc = msaaPipelineDesc;
    uiPipelineDesc.pipelineLayout = uiLayout.get();
    auto uiPipeline = device->createGraphicsPipeline(uiPipelineDesc);
    if (!msaaVertexShader || !msaaPixelShader || !msaaTarget ||
        !msaaSourceFramebuffer || !msaaTargetFramebuffer ||
        !msaaPipeline || !uiPipeline)
        return false;
    constexpr uint32_t logicalTextureIndex = 12345;
    constexpr uint32_t logicalTexture3DIndex = 23456;
    constexpr uint32_t logicalTextureCubeIndex = 34567;
    constexpr uint32_t logicalSamplerBase = 100;
    constexpr uint32_t replacementSamplerBase = 200;
    std::array<std::unique_ptr<RenderSampler>, 16> samplerObjects = {};
    std::array<std::unique_ptr<RenderSampler>, 16> replacementSamplerObjects = {};
    samplers->setSampler(0, sampler.get());
    replacementSamplers->setSampler(0, sampler.get());
    for (uint32_t i = 0; i < 16; ++i) {
        RenderSamplerDesc firstDesc;
        firstDesc.minFilter = (i & 1u) ? RenderFilter::NEAREST : RenderFilter::LINEAR;
        firstDesc.magFilter = (i & 1u) ? RenderFilter::LINEAR : RenderFilter::NEAREST;
        firstDesc.addressU = static_cast<RenderTextureAddressMode>(
            static_cast<uint32_t>(RenderTextureAddressMode::WRAP) + (i % 4u));
        RenderSamplerDesc secondDesc;
        secondDesc.minFilter = (i & 1u) ? RenderFilter::LINEAR : RenderFilter::NEAREST;
        secondDesc.magFilter = (i & 1u) ? RenderFilter::NEAREST : RenderFilter::LINEAR;
        secondDesc.addressU = static_cast<RenderTextureAddressMode>(
            static_cast<uint32_t>(RenderTextureAddressMode::MIRROR) + (i % 4u));
        samplerObjects[i] = device->createSampler(firstDesc);
        replacementSamplerObjects[i] = device->createSampler(secondDesc);
        if (!samplerObjects[i] || !replacementSamplerObjects[i]) return false;
        samplers->setSampler(logicalSamplerBase + i, samplerObjects[i].get());
        replacementSamplers->setSampler(replacementSamplerBase + i,
                                        replacementSamplerObjects[i].get());
    }
    // ImGui binds descriptor zero directly to s0; keep that entry consistent
    // with the expected replacement object as well.
    replacementSamplers->setSampler(0, replacementSamplerObjects[0].get());
    textures2D->setTexture(0, texture2D.get(), RenderTextureLayout::SHADER_READ);
    textures2D->setTexture(logicalTextureIndex, texture2D.get(), RenderTextureLayout::SHADER_READ);
    textures3D->setTexture(0, texture3D.get(), RenderTextureLayout::SHADER_READ);
    textures3D->setTexture(logicalTexture3DIndex, texture3D.get(), RenderTextureLayout::SHADER_READ);
    texturesCube->setTexture(0, textureCube.get(), RenderTextureLayout::SHADER_READ, cubeView.get());
    texturesCube->setTexture(logicalTextureCubeIndex, textureCube.get(), RenderTextureLayout::SHADER_READ, cubeView.get());


    struct SharedConstants {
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
    struct GammaConstants {
        float gammaR, gammaG, gammaB;
        uint32_t textureDescriptorIndex;
        int32_t viewportOffsetX, viewportOffsetY;
        int32_t viewportWidth, viewportHeight;
    };
    static_assert(sizeof(SharedConstants) == 276);
    static_assert(sizeof(GammaConstants) == 32);

    auto *memory = static_cast<uint8_t *>(upload->map());
    if (!memory) return false;
    std::memset(memory, 0, 65536);
    SharedConstants shared = {};
    shared.texture2DIndices[0] = logicalTextureIndex;
    shared.texture3DIndices[0] = logicalTexture3DIndex;
    shared.textureCubeIndices[0] = logicalTextureCubeIndex;
    for (uint32_t i = 0; i < 16; ++i)
        shared.samplerIndices[i] = replacementSamplerBase + i;
    std::memcpy(memory, &shared, sizeof(shared));
    upload->unmap();

    auto commands = queue->createCommandList();
    if (!commands) return false;
    commands->begin();

    // Main game layout: 3 texture spaces + sampler space + shared CBV.
    commands->setGraphicsPipelineLayout(mainLayout.get());
    commands->setGraphicsDescriptorSet(textures2D.get(), 0);
    commands->setGraphicsDescriptorSet(textures3D.get(), 1);
    commands->setGraphicsDescriptorSet(texturesCube.get(), 2);
    // Rebind the sampler table before root-descriptor remapping. The replacement
    // table must supply all sixteen physical slots, not stale objects from the
    // first table.
    commands->setGraphicsDescriptorSet(samplers.get(), 3);
    commands->setGraphicsDescriptorSet(replacementSamplers.get(), 3);
    commands->setGraphicsRootDescriptor(upload->at(0), 2);

    // Gamma correction: one texture table and a compact 32-byte CBV.
    memory = static_cast<uint8_t *>(upload->map());
    if (!memory) return false;
    GammaConstants gamma = {
        1.0f, 1.0f, 1.0f, logicalTextureIndex, 0, 0, 4, 4
    };
    std::memset(memory, 0, 65536);
    std::memcpy(memory, &gamma, sizeof(gamma));
    upload->unmap();
    commands->setGraphicsPipelineLayout(mainLayout.get());
    commands->setGraphicsDescriptorSet(textures2D.get(), 0);
    commands->setGraphicsRootDescriptor(upload->at(0), 2);

    // Copy shaders: one logical texture index in push constants.
    const uint32_t copyTextureIndex = logicalTextureIndex;
    commands->setGraphicsPipelineLayout(mainLayout.get());
    commands->setGraphicsDescriptorSet(textures2D.get(), 0);
    commands->setGraphicsPushConstants(0, &copyTextureIndex, 0, sizeof(copyTextureIndex));

    // UnleashedRecomp keeps all four bindless sets attached for the copy and
    // MSAA resolve path. Exercise the same remapping state, not only the
    // reduced set-zero-only case above.
    commands->setGraphicsDescriptorSet(textures3D.get(), 1);
    commands->setGraphicsDescriptorSet(texturesCube.get(), 2);
    commands->setGraphicsDescriptorSet(samplers.get(), 3);
    commands->setGraphicsPushConstants(0, &copyTextureIndex, 0, sizeof(copyTextureIndex));

    // ImGui: descriptor zero is reserved, so the remapper must choose slot one.
    const uint32_t imguiTextureIndex = 0x80000000u | logicalTextureIndex;
    commands->setGraphicsPipelineLayout(uiLayout.get());
    commands->setGraphicsDescriptorSet(textures2D.get(), 0);
    commands->setGraphicsDescriptorSet(replacementSamplers.get(), 1);
    commands->setGraphicsPushConstants(0, &imguiTextureIndex, 36, sizeof(imguiTextureIndex));

    // Render the MSAA source into a single-sample target. This verifies the
    // descriptor remap through an actual Texture2DMS shader read, not context
    // state inspection after ExecuteCommandList.
    commands->setFramebuffer(msaaSourceFramebuffer.get());
    commands->clearColor(0, RenderColor(0.25f, 0.5f, 0.75f, 1.0f));
    commands->setFramebuffer(msaaTargetFramebuffer.get());
    commands->clearColor(0, RenderColor(0.0f, 0.0f, 0.0f, 1.0f));
    commands->setGraphicsPipelineLayout(mainLayout.get());
    commands->setGraphicsDescriptorSet(textures2D.get(), 0);
    commands->setGraphicsDescriptorSet(textures3D.get(), 1);
    commands->setGraphicsDescriptorSet(texturesCube.get(), 2);
    commands->setGraphicsDescriptorSet(replacementSamplers.get(), 3);
    // Reapply the full SharedConstants payload after the compact gamma-CBV
    // path so the final recorded bindings exercise all sixteen logical indices.
    memory = static_cast<uint8_t *>(upload->map());
    if (!memory) return false;
    std::memset(memory, 0, 65536);
    std::memcpy(memory, &shared, sizeof(shared));
    upload->unmap();
    commands->setGraphicsRootDescriptor(upload->at(0), 2);
    commands->setPipeline(msaaPipeline.get());
    commands->setDepthBias(1.0f, 0.0f, 0.0f);
    commands->setDepthBias(1.0f, 0.0f, 0.0f); // Cached state reuse.
    commands->setViewports(RenderViewport(0.0f, 0.0f, 4.0f, 4.0f));
    commands->setScissors(RenderRect(0, 0, 2, 2));
    commands->setGraphicsPushConstants(0, &copyTextureIndex, 0, sizeof(copyTextureIndex));
    commands->drawInstanced(3, 1, 0, 0);

    // The real renderer switches from the game layout to the ImGui layout in
    // one command list. The old graphics pipeline must be invalidated, not
    // cause the layout switch to reject the command list.
    commands->setGraphicsPipelineLayout(uiLayout.get());
    commands->setPipeline(uiPipeline.get());
    commands->setGraphicsPipelineLayout(mainLayout.get());
    commands->setPipeline(msaaPipeline.get());

    commands->resetQueryPool(timestamps, 0, 2);
    commands->writeTimestamp(timestamps, 0);
    commands->writeTimestamp(timestamps, 1);
    commands->end();
    auto *native = dynamic_cast<D3D11CommandList *>(commands.get());
    if (!native || !native->isExecutable()) {
        std::fprintf(stderr, "Bindless remap smoke: %s\\n",
            native ? native->getError().c_str() : "command-list type mismatch");
        return false;
    }
    const RenderCommandList *list = commands.get();
    queue->executeCommandLists(&list, 1, nullptr, 0, nullptr, 0, fence);
    queue->waitForCommandFence(fence);

    // ExecuteCommandList(..., FALSE) deliberately does not preserve the
    // immediate-context state. Querying VS/GS/PS samplers here therefore
    // observes the post-execution context state, not the bindings recorded in
    // this deferred command list. The SharedConstants remapper validates and
    // binds all sixteen logical sampler entries while recording; the rendered
    // pixel readback below verifies the resulting GPU work. Keep the sampler
    // table fully populated so every logical entry is validated by the runtime.

    // Verify the resolved pixel through a staging texture.
    auto *nativeDevice = dynamic_cast<D3D11RenderDevice *>(device);
    auto *nativeTarget = dynamic_cast<D3D11Texture *>(msaaTarget.get());
    if (!nativeDevice || !nativeTarget || !nativeTarget->texture2D) return false;
    D3D11_TEXTURE2D_DESC stagingDesc = {};
    nativeTarget->texture2D->GetDesc(&stagingDesc);
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stagingDesc.MiscFlags = 0;
    stagingDesc.SampleDesc.Count = 1;
    stagingDesc.SampleDesc.Quality = 0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> stagingTexture;
    {
        std::lock_guard<std::mutex> lock(nativeDevice->context.immediateContextMutex);
        if (FAILED(nativeDevice->context.device->CreateTexture2D(
                &stagingDesc, nullptr, &stagingTexture))) return false;
        nativeDevice->context.immediateContext->CopyResource(
            stagingTexture.Get(), nativeTarget->texture2D.Get());
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(nativeDevice->context.immediateContext->Map(
                stagingTexture.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
        const auto *pixels = static_cast<const uint8_t *>(mapped.pData);
        const auto *inside = pixels + mapped.RowPitch + 4u;
        const auto *outside = pixels + (3u * mapped.RowPitch) + (3u * 4u);
        const uint8_t red = inside[0], green = inside[1];
        const uint8_t blue = inside[2], alpha = inside[3];
        const uint8_t outsideRed = outside[0], outsideGreen = outside[1];
        const uint8_t outsideBlue = outside[2], outsideAlpha = outside[3];
        const bool insideMatches =
            std::abs(static_cast<int>(red) - 64) <= 2 &&
            std::abs(static_cast<int>(green) - 128) <= 2 &&
            std::abs(static_cast<int>(blue) - 191) <= 2 &&
            alpha >= 253;
        const bool outsideMatches =
            outsideRed <= 2 && outsideGreen <= 2 &&
            outsideBlue <= 2 && outsideAlpha >= 253;
        nativeDevice->context.immediateContext->Unmap(stagingTexture.Get(), 0);
        if (!insideMatches || !outsideMatches) {
            std::fprintf(stderr,
                "MSAA/scissor smoke: inside (%u,%u,%u,%u), outside (%u,%u,%u,%u)\\n",
                red, green, blue, alpha,
                outsideRed, outsideGreen, outsideBlue, outsideAlpha);
            return false;
        }
    }

    // Exercise every logical sampler slot through the real SharedConstants remapper.
    // Scalar packoffset declarations preserve the tightly packed CPU layout.
    std::string samplerShaderSource = R"(
        cbuffer SharedConstants : register(b2) {
        uint texture2DIndex0 : packoffset(c0.x);
        uint texture2DIndex1 : packoffset(c0.y);
        uint texture2DIndex2 : packoffset(c0.z);
        uint texture2DIndex3 : packoffset(c0.w);
        uint texture2DIndex4 : packoffset(c1.x);
        uint texture2DIndex5 : packoffset(c1.y);
        uint texture2DIndex6 : packoffset(c1.z);
        uint texture2DIndex7 : packoffset(c1.w);
        uint texture2DIndex8 : packoffset(c2.x);
        uint texture2DIndex9 : packoffset(c2.y);
        uint texture2DIndex10 : packoffset(c2.z);
        uint texture2DIndex11 : packoffset(c2.w);
        uint texture2DIndex12 : packoffset(c3.x);
        uint texture2DIndex13 : packoffset(c3.y);
        uint texture2DIndex14 : packoffset(c3.z);
        uint texture2DIndex15 : packoffset(c3.w);
        uint texture3DIndex0 : packoffset(c4.x);
        uint texture3DIndex1 : packoffset(c4.y);
        uint texture3DIndex2 : packoffset(c4.z);
        uint texture3DIndex3 : packoffset(c4.w);
        uint texture3DIndex4 : packoffset(c5.x);
        uint texture3DIndex5 : packoffset(c5.y);
        uint texture3DIndex6 : packoffset(c5.z);
        uint texture3DIndex7 : packoffset(c5.w);
        uint texture3DIndex8 : packoffset(c6.x);
        uint texture3DIndex9 : packoffset(c6.y);
        uint texture3DIndex10 : packoffset(c6.z);
        uint texture3DIndex11 : packoffset(c6.w);
        uint texture3DIndex12 : packoffset(c7.x);
        uint texture3DIndex13 : packoffset(c7.y);
        uint texture3DIndex14 : packoffset(c7.z);
        uint texture3DIndex15 : packoffset(c7.w);
        uint textureCubeIndex0 : packoffset(c8.x);
        uint textureCubeIndex1 : packoffset(c8.y);
        uint textureCubeIndex2 : packoffset(c8.z);
        uint textureCubeIndex3 : packoffset(c8.w);
        uint textureCubeIndex4 : packoffset(c9.x);
        uint textureCubeIndex5 : packoffset(c9.y);
        uint textureCubeIndex6 : packoffset(c9.z);
        uint textureCubeIndex7 : packoffset(c9.w);
        uint textureCubeIndex8 : packoffset(c10.x);
        uint textureCubeIndex9 : packoffset(c10.y);
        uint textureCubeIndex10 : packoffset(c10.z);
        uint textureCubeIndex11 : packoffset(c10.w);
        uint textureCubeIndex12 : packoffset(c11.x);
        uint textureCubeIndex13 : packoffset(c11.y);
        uint textureCubeIndex14 : packoffset(c11.z);
        uint textureCubeIndex15 : packoffset(c11.w);
        uint samplerIndex0 : packoffset(c12.x);
        uint samplerIndex1 : packoffset(c12.y);
        uint samplerIndex2 : packoffset(c12.z);
        uint samplerIndex3 : packoffset(c12.w);
        uint samplerIndex4 : packoffset(c13.x);
        uint samplerIndex5 : packoffset(c13.y);
        uint samplerIndex6 : packoffset(c13.z);
        uint samplerIndex7 : packoffset(c13.w);
        uint samplerIndex8 : packoffset(c14.x);
        uint samplerIndex9 : packoffset(c14.y);
        uint samplerIndex10 : packoffset(c14.z);
        uint samplerIndex11 : packoffset(c14.w);
        uint samplerIndex12 : packoffset(c15.x);
        uint samplerIndex13 : packoffset(c15.y);
        uint samplerIndex14 : packoffset(c15.z);
        uint samplerIndex15 : packoffset(c15.w);
            uint booleans : packoffset(c16.x);
            uint swappedTexcoords : packoffset(c16.y);
            float halfPixelOffsetX : packoffset(c16.z);
            float halfPixelOffsetY : packoffset(c16.w);
            float alphaThreshold : packoffset(c17.x);
        };
        Texture2D<float4> g_Textures[16] : register(t0);
        SamplerState g_Samplers[16] : register(s0);
        float4 PSMain(float4 position : SV_Position) : SV_Target0 {
            const float2 uv = float2(0.5f, 0.5f);
            float4 color = halfPixelOffsetX;
            color += g_Textures[0].SampleLevel(g_Samplers[0], uv, 0.0f);
            color += g_Textures[1].SampleLevel(g_Samplers[1], uv, 0.0f);
            color += g_Textures[2].SampleLevel(g_Samplers[2], uv, 0.0f);
            color += g_Textures[3].SampleLevel(g_Samplers[3], uv, 0.0f);
            color += g_Textures[4].SampleLevel(g_Samplers[4], uv, 0.0f);
            color += g_Textures[5].SampleLevel(g_Samplers[5], uv, 0.0f);
            color += g_Textures[6].SampleLevel(g_Samplers[6], uv, 0.0f);
            color += g_Textures[7].SampleLevel(g_Samplers[7], uv, 0.0f);
            color += g_Textures[8].SampleLevel(g_Samplers[8], uv, 0.0f);
            color += g_Textures[9].SampleLevel(g_Samplers[9], uv, 0.0f);
            color += g_Textures[10].SampleLevel(g_Samplers[10], uv, 0.0f);
            color += g_Textures[11].SampleLevel(g_Samplers[11], uv, 0.0f);
            color += g_Textures[12].SampleLevel(g_Samplers[12], uv, 0.0f);
            color += g_Textures[13].SampleLevel(g_Samplers[13], uv, 0.0f);
            color += g_Textures[14].SampleLevel(g_Samplers[14], uv, 0.0f);
            color += g_Textures[15].SampleLevel(g_Samplers[15], uv, 0.0f);
            return color / 16.0f;
        }
    )";
    Microsoft::WRL::ComPtr<ID3DBlob> samplerPixelBytecode;
    Microsoft::WRL::ComPtr<ID3DBlob> samplerCompileErrors;
    HRESULT samplerHr = D3DCompile(samplerShaderSource.data(), samplerShaderSource.size(),
        "plume_d3d11_sampler_slots.hlsl", nullptr, nullptr, "PSMain", "ps_5_0",
        D3DCOMPILE_ENABLE_STRICTNESS, 0, &samplerPixelBytecode, &samplerCompileErrors);
    if (FAILED(samplerHr) || !samplerPixelBytecode) {
        if (samplerCompileErrors) std::fprintf(stderr, "Sampler slots PS compile: %s\\n",
            static_cast<const char *>(samplerCompileErrors->GetBufferPointer()));
        return false;
    }
    auto samplerPixelShader = device->createShader(samplerPixelBytecode->GetBufferPointer(),
        samplerPixelBytecode->GetBufferSize(), "PSMain", RenderShaderFormat::DXBC);
    auto samplerSource = device->createTexture(RenderTextureDesc::ColorTarget(
        4, 4, RenderFormat::R8G8B8A8_UNORM));
    auto samplerTarget = device->createTexture(RenderTextureDesc::ColorTarget(
        4, 4, RenderFormat::R8G8B8A8_UNORM));
    if (!samplerPixelShader || !samplerSource || !samplerTarget) return false;
    textures2D->setTexture(logicalTextureIndex, samplerSource.get(),
                           RenderTextureLayout::SHADER_READ);
    const RenderTexture *samplerSourceAttachment[] = { samplerSource.get() };
    const RenderTexture *samplerTargetAttachment[] = { samplerTarget.get() };
    auto samplerSourceFramebuffer = device->createFramebuffer(
        RenderFramebufferDesc(samplerSourceAttachment, 1));
    auto samplerTargetFramebuffer = device->createFramebuffer(
        RenderFramebufferDesc(samplerTargetAttachment, 1));
    if (!samplerSourceFramebuffer || !samplerTargetFramebuffer) return false;
    RenderGraphicsPipelineDesc samplerPipelineDesc;
    samplerPipelineDesc.pipelineLayout = mainLayout.get();
    samplerPipelineDesc.vertexShader = msaaVertexShader.get();
    samplerPipelineDesc.pixelShader = samplerPixelShader.get();
    samplerPipelineDesc.renderTargetCount = 1;
    samplerPipelineDesc.renderTargetFormat[0] = RenderFormat::R8G8B8A8_UNORM;
    auto samplerPipeline = device->createGraphicsPipeline(samplerPipelineDesc);
    if (!samplerPipeline) return false;

    // Every 2D logical index must reference the single-sample source in this
    // pass; the preceding MSAA pass intentionally used a multisample SRV.
    for (uint32_t i = 0; i < 16; ++i)
        shared.texture2DIndices[i] = logicalTextureIndex;
    memory = static_cast<uint8_t *>(upload->map());
    if (!memory) return false;
    std::memset(memory, 0, 65536);
    std::memcpy(memory, &shared, sizeof(shared));
    upload->unmap();

    auto samplerCommands = queue->createCommandList();
    if (!samplerCommands) return false;
    samplerCommands->begin();
    samplerCommands->setFramebuffer(samplerSourceFramebuffer.get());
    samplerCommands->clearColor(0, RenderColor(0.25f, 0.5f, 0.75f, 1.0f));
    samplerCommands->setFramebuffer(samplerTargetFramebuffer.get());
    samplerCommands->clearColor(0, RenderColor(0.0f, 0.0f, 0.0f, 1.0f));
    samplerCommands->setGraphicsPipelineLayout(mainLayout.get());
    samplerCommands->setGraphicsDescriptorSet(textures2D.get(), 0);
    samplerCommands->setGraphicsDescriptorSet(textures3D.get(), 1);
    samplerCommands->setGraphicsDescriptorSet(texturesCube.get(), 2);
    samplerCommands->setGraphicsDescriptorSet(replacementSamplers.get(), 3);
    samplerCommands->setGraphicsRootDescriptor(upload->at(0), 2);
    samplerCommands->setPipeline(samplerPipeline.get());
    samplerCommands->setViewports(RenderViewport(0.0f, 0.0f, 4.0f, 4.0f));
    samplerCommands->drawInstanced(3, 1, 0, 0);
    samplerCommands->end();
    auto *samplerNative = dynamic_cast<D3D11CommandList *>(samplerCommands.get());
    if (!samplerNative || !samplerNative->isExecutable()) {
        std::fprintf(stderr, "Sampler slots smoke: %s\\n",
            samplerNative ? samplerNative->getError().c_str() : "command-list type mismatch");
        return false;
    }
    const RenderCommandList *samplerList = samplerCommands.get();
    queue->executeCommandLists(&samplerList, 1, nullptr, 0, nullptr, 0, fence);
    queue->waitForCommandFence(fence);

    auto *samplerNativeTarget = dynamic_cast<D3D11Texture *>(samplerTarget.get());
    if (!nativeDevice || !samplerNativeTarget || !samplerNativeTarget->texture2D) return false;
    D3D11_TEXTURE2D_DESC samplerStagingDesc = {};
    samplerNativeTarget->texture2D->GetDesc(&samplerStagingDesc);
    samplerStagingDesc.Usage = D3D11_USAGE_STAGING;
    samplerStagingDesc.BindFlags = 0;
    samplerStagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    samplerStagingDesc.MiscFlags = 0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> samplerStaging;
    {
        std::lock_guard<std::mutex> lock(nativeDevice->context.immediateContextMutex);
        if (FAILED(nativeDevice->context.device->CreateTexture2D(
                &samplerStagingDesc, nullptr, &samplerStaging))) return false;
        nativeDevice->context.immediateContext->CopyResource(
            samplerStaging.Get(), samplerNativeTarget->texture2D.Get());
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(nativeDevice->context.immediateContext->Map(
                samplerStaging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
        const auto *pixel = static_cast<const uint8_t *>(mapped.pData) +
            (2u * mapped.RowPitch) + (2u * 4u);
        const uint8_t red = pixel[0], green = pixel[1];
        const uint8_t blue = pixel[2], alpha = pixel[3];
        const bool pixelMatches =
            std::abs(static_cast<int>(red) - 64) <= 2 &&
            std::abs(static_cast<int>(green) - 128) <= 2 &&
            std::abs(static_cast<int>(blue) - 191) <= 2 &&
            alpha >= 253;
        nativeDevice->context.immediateContext->Unmap(samplerStaging.Get(), 0);
        if (!pixelMatches) {
            std::fprintf(stderr,
                "Sampler slots smoke: center pixel mismatch (got %u,%u,%u,%u)\\n",
                red, green, blue, alpha);
            return false;
        }
    }

    timestamps->queryResults();
    const uint64_t *timestampResults = timestamps->getResults();
    return timestampResults && (timestampResults[0] != 0 || timestampResults[1] != 0);
}

static bool runCopyQueueSmoke(RenderDevice *device, RenderCommandFence *fence) {
    auto copyQueue = device->createCommandQueue(RenderCommandListType::COPY);
    auto upload = device->createBuffer(RenderBufferDesc::UploadBuffer(256));
    auto destinationA = device->createBuffer(RenderBufferDesc::DefaultBuffer(256));
    auto destinationB = device->createBuffer(RenderBufferDesc::DefaultBuffer(256));
    auto readbackA = device->createBuffer(RenderBufferDesc::ReadbackBuffer(256));
    auto readbackB = device->createBuffer(RenderBufferDesc::ReadbackBuffer(256));
    auto sourceTexture = device->createTexture(RenderTextureDesc::Texture2D(
        4, 4, 1, RenderFormat::R8G8B8A8_UNORM));
    auto destinationTexture = device->createTexture(RenderTextureDesc::Texture2D(
        4, 4, 1, RenderFormat::R8G8B8A8_UNORM));
    if (!copyQueue || !upload || !destinationA || !destinationB ||
        !readbackA || !readbackB || !sourceTexture || !destinationTexture)
        return false;

    auto *bytes = static_cast<uint8_t *>(upload->map());
    if (!bytes) return false;
    for (uint32_t i = 0; i < 256; ++i) bytes[i] = static_cast<uint8_t>(i);
    upload->unmap();

    auto commandsA = copyQueue->createCommandList();
    if (!commandsA) return false;
    commandsA->begin();
    commandsA->copyBuffer(destinationA.get(), upload.get());
    commandsA->copyBufferRegion(destinationA->at(64), upload->at(0), 64);
    commandsA->copyTexture(destinationTexture.get(), sourceTexture.get());
    commandsA->copyBuffer(readbackA.get(), destinationA.get());
    commandsA->end();

    // Reuse the same upload buffer before submitting list A. The deferred
    // context must retain A's WRITE_DISCARD version independently of B.
    bytes = static_cast<uint8_t *>(upload->map());
    if (!bytes) return false;
    for (uint32_t i = 0; i < 256; ++i) bytes[i] = static_cast<uint8_t>(255 - i);
    upload->unmap();

    auto commandsB = copyQueue->createCommandList();
    if (!commandsB) return false;
    commandsB->begin();
    commandsB->copyBuffer(destinationB.get(), upload.get());
    commandsB->copyBuffer(readbackB.get(), destinationB.get());
    commandsB->end();

    auto *nativeA = dynamic_cast<D3D11CommandList *>(commandsA.get());
    auto *nativeB = dynamic_cast<D3D11CommandList *>(commandsB.get());
    if (!nativeA || !nativeA->isExecutable() ||
        !nativeB || !nativeB->isExecutable()) {
        std::fprintf(stderr, "Copy queue smoke: %s\\n",
            !nativeA ? "command-list A type mismatch" :
            !nativeA->isExecutable() ? nativeA->getError().c_str() :
            !nativeB ? "command-list B type mismatch" : nativeB->getError().c_str());
        return false;
    }

    const RenderCommandList *lists[] = { commandsA.get(), commandsB.get() };
    copyQueue->executeCommandLists(lists, 2, nullptr, 0, nullptr, 0, fence);
    copyQueue->waitForCommandFence(fence);

    auto *copiedA = static_cast<const uint8_t *>(readbackA->map());
    if (!copiedA) return false;
    bool dataMatchesA = true;
    for (uint32_t i = 0; i < 256; ++i) {
        const uint8_t expected = static_cast<uint8_t>(
            i < 64 ? i : (i < 128 ? i - 64 : i));
        if (copiedA[i] != expected) {
            dataMatchesA = false;
            break;
        }
    }
    readbackA->unmap();

    auto *copiedB = static_cast<const uint8_t *>(readbackB->map());
    if (!copiedB) return false;
    bool dataMatchesB = true;
    for (uint32_t i = 0; i < 256; ++i) {
        if (copiedB[i] != static_cast<uint8_t>(255 - i)) {
            dataMatchesB = false;
            break;
        }
    }
    readbackB->unmap();
    return dataMatchesA && dataMatchesB;
}

int main() {
    D3D11RenderInterface renderInterface(true);
    auto device = renderInterface.createDevice();
    if (!device) return fail(20, "createDevice");

    auto queue = device->createCommandQueue(RenderCommandListType::DIRECT);
    auto fence = device->createCommandFence();
    auto timestamps = device->createQueryPool(2);
    if (!queue || !fence || !timestamps) return fail(21, "create direct queue/fence/query pool");
    if (!runGraphicsPipelineSmoke(device.get(), queue.get(), fence.get()))
        return fail(49, "DXBC shader creation, graphics pipeline and draw submission");
    if (!runBindlessRemapSmoke(device.get(), queue.get(), fence.get(), timestamps.get()))
        return fail(47, "main/gamma/copy/ImGui bindless descriptor remapping");
    if (!runCopyQueueSmoke(device.get(), fence.get()))
        return fail(48, "COPY queue buffer/texture transfers");

    auto target = device->createTexture(
        RenderTextureDesc::ColorTarget(320, 240, RenderFormat::R8G8B8A8_UNORM));
    if (!target) return fail(22, "create render target");

    const RenderTexture *attachments[] = { target.get() };
    auto framebuffer = device->createFramebuffer(RenderFramebufferDesc(attachments, 1));
    if (!framebuffer) return fail(23, "create framebuffer");

    auto commands = queue->createCommandList();
    if (!commands) return fail(24, "create direct command list");

    auto uploadBuffer = device->createBuffer(RenderBufferDesc::UploadBuffer(64));
    auto defaultBuffer = device->createBuffer(RenderBufferDesc::DefaultBuffer(64));
    auto readbackBuffer = device->createBuffer(RenderBufferDesc::ReadbackBuffer(64));
    auto copyQueue = device->createCommandQueue(RenderCommandListType::COPY);
    auto copyFence = device->createCommandFence();
    auto textureUpload = device->createBuffer(RenderBufferDesc::UploadBuffer(64));
    auto uploadTexture = device->createTexture(RenderTextureDesc::Texture2D(
        4, 4, 1, RenderFormat::R8G8B8A8_UNORM));
    auto copiedTexture = device->createTexture(RenderTextureDesc::Texture2D(
        4, 4, 1, RenderFormat::R8G8B8A8_UNORM));
    if (!uploadBuffer) return fail(261, "create uploadBuffer");
    if (!defaultBuffer) return fail(262, "create defaultBuffer");
    if (!readbackBuffer) return fail(263, "create readbackBuffer");
    if (!copyQueue) return fail(264, "create COPY queue");
    if (!copyFence) return fail(265, "create COPY fence");
    if (!textureUpload) return fail(266, "create textureUpload");
    if (!uploadTexture) return fail(267, "create uploadTexture");
    if (!copiedTexture) return fail(268, "create copiedTexture");
    uint8_t expected[64] = {};
    for (uint32_t i = 0; i < sizeof(expected); ++i) expected[i] = static_cast<uint8_t>(i * 3u + 1u);
    auto *upload = static_cast<uint8_t *>(uploadBuffer->map());
    if (!upload) return fail(27, "map upload buffer");
    std::memcpy(upload, expected, sizeof(expected));
    uploadBuffer->unmap();
    auto *textureBytes = static_cast<uint8_t *>(textureUpload->map());
    if (!textureBytes) return fail(32, "map texture upload buffer");
    for (uint32_t i = 0; i < 64; ++i) textureBytes[i] = static_cast<uint8_t>(255u - i);
    textureUpload->unmap();
    commands->begin();
    commands->resetQueryPool(timestamps.get(), 0, 2);
    commands->writeTimestamp(timestamps.get(), 0);
    commands->setFramebuffer(framebuffer.get());
    commands->clearColor(0, RenderColor(0.08f, 0.16f, 0.28f, 1.0f));
    commands->writeTimestamp(timestamps.get(), 1);
    commands->end();
    auto *nativeCommands = dynamic_cast<D3D11CommandList *>(commands.get());
    if (!nativeCommands || !nativeCommands->isExecutable())
        return fail(35, nativeCommands ? nativeCommands->getError().c_str() : "DIRECT command-list type mismatch");

    const RenderCommandList *list = commands.get();
    queue->executeCommandLists(&list, 1, nullptr, 0, nullptr, 0, fence.get());
    queue->waitForCommandFence(fence.get());

    auto copyCommands = copyQueue->createCommandList();
    if (!copyCommands) return fail(28, "create COPY command list");
    copyCommands->begin();
    copyCommands->copyBufferRegion(defaultBuffer->at(0), uploadBuffer->at(0), sizeof(expected));
    copyCommands->copyBufferRegion(readbackBuffer->at(0), defaultBuffer->at(0), sizeof(expected));
    copyCommands->copyTextureRegion(
        RenderTextureCopyLocation::Subresource(uploadTexture.get(), 0),
        RenderTextureCopyLocation::PlacedFootprint(textureUpload.get(),
            RenderFormat::R8G8B8A8_UNORM, 4, 4, 1, 4, 0));
    copyCommands->copyTexture(copiedTexture.get(), uploadTexture.get());
    copyCommands->end();
    auto *nativeCopyCommands = dynamic_cast<D3D11CommandList *>(copyCommands.get());
    if (!nativeCopyCommands || !nativeCopyCommands->isExecutable()) return fail(34, nativeCopyCommands ? nativeCopyCommands->getError().c_str() : "COPY command-list type mismatch");
    const RenderCommandList *copyList = copyCommands.get();
    copyQueue->executeCommandLists(&copyList, 1, nullptr, 0, nullptr, 0, copyFence.get());
    copyQueue->waitForCommandFence(copyFence.get());
    auto *readback = static_cast<const uint8_t *>(readbackBuffer->map());
    if (!readback) return fail(29, "map readback buffer");
    const bool copyMatches = std::memcmp(readback, expected, sizeof(expected)) == 0;
    readbackBuffer->unmap();
    if (!copyMatches) return fail(31, "upload/default/readback buffer data mismatch");

    timestamps->queryResults();

    const uint64_t *values = timestamps->getResults();
    if (!values || timestamps->getCount() != 2 ||
        !values[0] || !values[1] || values[1] < values[0]) return fail(30, "timestamp query results invalid");

    // A hidden HWND lets hosted Windows runners exercise the DXGI wrapper
    // when their window station permits swapchains. Headless sessions may
    // reject CreateSwapChainForHwnd; that is reported as a skip, not a false pass.
    const HINSTANCE instance = GetModuleHandleA(nullptr);
    const char *className = "PlumeD3D11WarpSmokeWindow";
    WNDCLASSA windowClass = {};
    windowClass.lpfnWndProc = DefWindowProcA;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = className;
    if (RegisterClassA(&windowClass) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        HWND window = CreateWindowExA(0, className, "Plume D3D11 WARP smoke",
            WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 320, 240,
            nullptr, nullptr, instance, nullptr);
        if (window) {
            // A visible, non-activating window gives DXGI a real client surface
            // on hosted runners; a never-shown HWND can expose only buffer zero.
            ShowWindow(window, SW_SHOWNOACTIVATE);
            UpdateWindow(window);
            auto swapChain = queue->createSwapChain(
                RenderSwapChainDesc(window, RenderFormat::R8G8B8A8_UNORM, 2));
            if (swapChain) {
                uint32_t imageIndex = 0;
                if (!swapChain->acquireTexture(nullptr, &imageIndex))
                    return fail(40, "acquire DXGI swapchain image");
                const RenderTexture *backbuffer = swapChain->getTexture(imageIndex);
                if (!backbuffer) return fail(41, "get DXGI swapchain backbuffer");
                const RenderTexture *backbuffers[] = { backbuffer };
                auto swapFramebuffer = device->createFramebuffer(
                    RenderFramebufferDesc(backbuffers, 1));
                if (!swapFramebuffer) return fail(42, "create DXGI swapchain framebuffer");
                auto presentCommands = queue->createCommandList();
                if (!presentCommands) return fail(43, "create DXGI present command list");
                presentCommands->begin();
                presentCommands->setFramebuffer(swapFramebuffer.get());
                presentCommands->clearColor(0, RenderColor(0.1f, 0.2f, 0.3f, 1.0f));
                presentCommands->end();
                auto *nativePresentCommands =
                    dynamic_cast<D3D11CommandList *>(presentCommands.get());
                if (!nativePresentCommands || !nativePresentCommands->isExecutable())
                    return fail(44, nativePresentCommands
                        ? nativePresentCommands->getError().c_str()
                        : "DXGI present command-list type mismatch");
                const RenderCommandList *presentList = presentCommands.get();
                queue->executeCommandLists(&presentList, 1, nullptr, 0, nullptr, 0, fence.get());
                queue->waitForCommandFence(fence.get());
                if (!swapChain->present(imageIndex, nullptr, 0))
                    return fail(45, "present DXGI swapchain image");

                // DXGI ResizeBuffers requires every application-held reference
                // to the old backbuffer to be released. The framebuffer owns an
                // RTV reference, and the deferred command list can retain its
                // recorded resource references even after execution completes.
                presentCommands.reset();
                swapFramebuffer.reset();

                SetWindowPos(window, nullptr, 0, 0, 480, 360,
                    SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                if (!swapChain->needsResize())
                    return fail(46, "window resize did not invalidate DXGI buffers");
                if (!swapChain->resize())
                    return fail(46, "resize DXGI swapchain");

                // A successful ResizeBuffers is not sufficient: reacquire the
                // new backbuffer, render to it, and present it. This catches
                // stale backbuffer/RTV state and broken post-resize acquisition.
                swapChain->wait();
                uint32_t resizedImageIndex = 0;
                if (!swapChain->acquireTexture(nullptr, &resizedImageIndex))
                    return fail(47, "acquire DXGI swapchain image after resize");
                const RenderTexture *resizedBackbuffer =
                    swapChain->getTexture(resizedImageIndex);
                if (!resizedBackbuffer)
                    return fail(48, "get DXGI swapchain backbuffer after resize");
                const RenderTexture *resizedBackbuffers[] = { resizedBackbuffer };
                auto resizedFramebuffer = device->createFramebuffer(
                    RenderFramebufferDesc(resizedBackbuffers, 1));
                if (!resizedFramebuffer)
                    return fail(49, "create DXGI framebuffer after resize");
                auto resizedCommands = queue->createCommandList();
                if (!resizedCommands)
                    return fail(50, "create DXGI command list after resize");
                resizedCommands->begin();
                resizedCommands->setFramebuffer(resizedFramebuffer.get());
                resizedCommands->clearColor(0,
                    RenderColor(0.3f, 0.2f, 0.1f, 1.0f));
                resizedCommands->end();
                auto *nativeResizedCommands =
                    dynamic_cast<D3D11CommandList *>(resizedCommands.get());
                if (!nativeResizedCommands ||
                    !nativeResizedCommands->isExecutable())
                    return fail(51, nativeResizedCommands
                        ? nativeResizedCommands->getError().c_str()
                        : "DXGI post-resize command-list type mismatch");
                const RenderCommandList *resizedList = resizedCommands.get();
                queue->executeCommandLists(&resizedList, 1, nullptr, 0,
                    nullptr, 0, fence.get());
                queue->waitForCommandFence(fence.get());
                if (!swapChain->present(resizedImageIndex, nullptr, 0))
                    return fail(52, "present DXGI swapchain image after resize");
                resizedCommands.reset();
                resizedFramebuffer.reset();
                swapChain->wait();
            } else {
                std::puts("DXGI swapchain smoke skipped: this Windows runner has no usable HWND swapchain session.");
            }
            DestroyWindow(window);
        }
        UnregisterClassA(className, instance);
    }

    std::puts("D3D11 WARP offscreen render, copies, timestamp and optional DXGI smoke test completed.");
    return 0;
}
