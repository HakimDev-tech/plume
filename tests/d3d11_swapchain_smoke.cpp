// Standalone D3D11 WARP smoke test: offscreen render target + timestamp queries.
// A desktop HWND/DXGI swapchain is intentionally tested separately because
// hosted Windows CI runners do not guarantee an interactive desktop session.
#include "plume_d3d11_render_device.h"

#include <cstdio>

using namespace plume;

int main() {
    D3D11RenderInterface renderInterface(true);
    auto device = renderInterface.createDevice();
    if (!device) return 20;

    auto queue = device->createCommandQueue(RenderCommandListType::DIRECT);
    auto fence = device->createCommandFence();
    auto timestamps = device->createQueryPool(2);
    if (!queue || !fence || !timestamps) return 21;

    auto target = device->createTexture(
        RenderTextureDesc::ColorTarget(320, 240, RenderFormat::R8G8B8A8_UNORM));
    if (!target) return 22;

    const RenderTexture *attachments[] = { target.get() };
    auto framebuffer = device->createFramebuffer(RenderFramebufferDesc(attachments, 1));
    if (!framebuffer) return 23;

    auto commands = queue->createCommandList();
    if (!commands) return 24;
    commands->begin();
    commands->resetQueryPool(timestamps.get(), 0, 2);
    commands->writeTimestamp(timestamps.get(), 0);
    commands->setFramebuffer(framebuffer.get());
    commands->clearColor(0, RenderColor(0.08f, 0.16f, 0.28f, 1.0f));
    commands->writeTimestamp(timestamps.get(), 1);
    commands->end();
    if (!commands->isExecutable()) return 25;

    const RenderCommandList *list = commands.get();
    queue->executeCommandLists(&list, 1, nullptr, 0, nullptr, 0, fence.get());
    queue->waitForCommandFence(fence.get());
    timestamps->queryResults();

    const uint64_t *values = timestamps->getResults();
    if (!values || timestamps->getCount() != 2 ||
        !values[0] || !values[1] || values[1] < values[0]) return 30;

    std::puts("D3D11 WARP offscreen render and timestamp smoke test completed.");
    return 0;
}
