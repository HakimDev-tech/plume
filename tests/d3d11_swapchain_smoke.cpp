// Standalone D3D11 RHI smoke test: clear -> present -> resize -> clear -> present.
#include "plume_d3d11_render_device.h"
#include "plume_d3d11_swapchain.h"

#include <windows.h>
#include <cstdio>

using namespace plume;

static LRESULT CALLBACK SmokeWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(window, message, wParam, lParam);
}

static bool pumpMessages() {
    MSG message = {};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) return false;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return true;
}

static bool clearAndPresent(RenderDevice *device, RenderCommandQueue *queue,
                            RenderSwapChain *swapChain, RenderCommandFence *fence,
                            RenderQueryPool *timestamps, RenderColor color) {
    uint32_t imageIndex = 0;
    if (!swapChain->acquireTexture(nullptr, &imageIndex)) return false;

    RenderTexture *colorTexture = swapChain->getTexture(imageIndex);
    if (!colorTexture) return false;
    const RenderTexture *attachments[] = { colorTexture };
    RenderFramebufferDesc framebufferDesc(attachments, 1);
    auto framebuffer = device->createFramebuffer(framebufferDesc);
    if (!framebuffer) return false;

    auto commands = queue->createCommandList();
    if (!commands) return false;
    commands->begin();
    commands->resetQueryPool(timestamps, 0, 2);
    commands->writeTimestamp(timestamps, 0);
    commands->setFramebuffer(framebuffer.get());
    commands->clearColor(0, color);
    commands->writeTimestamp(timestamps, 1);
    commands->end();

    const RenderCommandList *list = commands.get();
    queue->executeCommandLists(&list, 1, nullptr, 0, nullptr, 0, fence);
    queue->waitForCommandFence(fence);
    timestamps->queryResults();
    const uint64_t *values = timestamps->getResults();
    if (!values || timestamps->getCount() != 2 ||
        !values[0] || values[1] < values[0]) return false;
    return swapChain->present(imageIndex, nullptr, 0);
}

int main() {
    HINSTANCE instance = GetModuleHandleW(nullptr);
    const wchar_t *className = L"PlumeD3D11SwapChainSmoke";
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = SmokeWindowProc;
    wc.lpszClassName = className;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return 10;

    HWND window = CreateWindowExW(0, className, L"Plume D3D11 swapchain smoke test",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 640, 480,
        nullptr, nullptr, instance, nullptr);
    if (!window) return 11;
    ShowWindow(window, SW_SHOW);
    UpdateWindow(window);

    D3D11RenderInterface renderInterface(true);
    auto device = renderInterface.createDevice();
    if (!device) return 20;
    auto queue = device->createCommandQueue(RenderCommandListType::DIRECT);
    auto fence = device->createCommandFence();
    auto timestamps = device->createQueryPool(2);
    if (!queue || !fence || !timestamps) return 21;

    RenderSwapChainDesc desc(window, RenderFormat::B8G8R8A8_UNORM, 2);
    auto swapChain = queue->createSwapChain(desc);
    if (!swapChain || swapChain->isEmpty()) return 22;

    if (!clearAndPresent(device.get(), queue.get(), swapChain.get(), fence.get(), timestamps.get(),
                         RenderColor(0.08f, 0.16f, 0.28f, 1.0f))) return 30;

    if (!SetWindowPos(window, nullptr, 0, 0, 800, 600,
                      SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE)) return 40;
    pumpMessages();
    if (!swapChain->needsResize() || !swapChain->resize()) return 41;
    if (swapChain->getWidth() != 800 || swapChain->getHeight() != 600) return 42;

    if (!clearAndPresent(device.get(), queue.get(), swapChain.get(), fence.get(), timestamps.get(),
                         RenderColor(0.22f, 0.08f, 0.12f, 1.0f))) return 50;

    swapChain->wait();
    DestroyWindow(window);
    UnregisterClassW(className, instance);
    std::puts("D3D11 swapchain smoke test completed.");
    return 0;
}
