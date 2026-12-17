// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#pragma once

#include "plume_render_interface.h"

#include <cstdint>
#include <vector>
#include <d3d11.h>
#include <wrl/client.h>

namespace plume {

struct D3D11DeviceContext;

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

 
// Timestamp query pool. Results are normalized to nanoseconds, matching the
// RenderQueryPool contract used by the D3D12 backend and the frame profiler.
struct D3D11TimestampQueryPool final : RenderQueryPool {
    D3D11DeviceContext *deviceContext = nullptr;
    std::vector<Microsoft::WRL::ComPtr<ID3D11Query>> timestamps;
    Microsoft::WRL::ComPtr<ID3D11Query> disjoint;
    std::vector<uint64_t> results;
    std::vector<bool> written;
    uint32_t activeFirst = 0;
    uint32_t activeCount = 0;
    bool rangeActive = false;
    bool valid = false;

    bool create(D3D11DeviceContext *context, uint32_t queryCount) noexcept;
    bool beginRange(ID3D11DeviceContext *deferredContext,
                    uint32_t first, uint32_t count) noexcept;
    bool writeTimestamp(ID3D11DeviceContext *deferredContext,
                        uint32_t index) noexcept;
    void queryResults() override;
    const uint64_t *getResults() const override;
    uint32_t getCount() const override;
};

} // namespace plume
