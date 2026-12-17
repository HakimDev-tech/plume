// Standalone D3D11 WARP smoke test: offscreen render target + timestamp queries.
// A desktop HWND/DXGI swapchain is intentionally tested separately because
// hosted Windows CI runners do not guarantee an interactive desktop session.
#include "plume_d3d11_render_device.h"
#include "plume_d3d11_command_queue.h"

#include <cstdio>
#include <cstring>

using namespace plume;

static int fail(int code, const char *stage) {
    std::fprintf(stderr, "D3D11 WARP smoke failure %d: %s\\n", code, stage);
    std::fflush(stderr);
    return code;
}

int main() {
    D3D11RenderInterface renderInterface(true);
    auto device = renderInterface.createDevice();
    if (!device) return fail(20, "createDevice");

    auto queue = device->createCommandQueue(RenderCommandListType::DIRECT);
    auto fence = device->createCommandFence();
    auto timestamps = device->createQueryPool(2);
    if (!queue || !fence || !timestamps) return fail(21, "create direct queue/fence/query pool");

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

    std::puts("D3D11 WARP offscreen render and timestamp smoke test completed.");
    return 0;
}
