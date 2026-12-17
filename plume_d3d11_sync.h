// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#pragma once

#include "plume_render_interface.h"

#include <d3d11.h>
#include <wrl/client.h>

namespace plume {

// D3D11 has no native queue semaphore/fence objects. This object represents
// completion of all commands submitted before End() on the immediate context.
// Waiting is a CPU wait; it does not provide cross-queue GPU scheduling.
struct D3D11EventSync final : RenderCommandFence, RenderCommandSemaphore {
    Microsoft::WRL::ComPtr<ID3D11Query> query;
    bool submitted = false;
    bool completed = false;

    D3D11EventSync() = default;
    D3D11EventSync(const D3D11EventSync &) = delete;
    D3D11EventSync &operator=(const D3D11EventSync &) = delete;

    bool create(ID3D11Device *device) noexcept;
    bool signal(ID3D11DeviceContext *context) noexcept;
    // Returns false only when GetData reports a device/API failure.
    // A successful call with *complete == false means the GPU is still busy.
    bool poll(ID3D11DeviceContext *context, bool *complete) noexcept;
    bool wait(ID3D11DeviceContext *context) noexcept;
    bool isSubmitted() const noexcept { return submitted; }
};

} // namespace plume
