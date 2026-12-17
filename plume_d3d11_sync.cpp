// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#include "plume_d3d11_sync.h"
#include "plume_d3d11_device.h"

#include <algorithm>
#include <windows.h>

namespace plume {

bool D3D11EventSync::create(ID3D11Device *device) noexcept {
    if (!device) return false;
    query.Reset();
    submitted = false;
    completed = false;

    D3D11_QUERY_DESC desc = {};
    desc.Query = D3D11_QUERY_EVENT;
    desc.MiscFlags = 0;
    return SUCCEEDED(device->CreateQuery(&desc, &query)) && query;
}

bool D3D11EventSync::signal(ID3D11DeviceContext *context) noexcept {
    if (!context || !query) return false;
    if (submitted && !completed) {
        const HRESULT status = context->GetData(query.Get(), nullptr, 0,
                                                D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (status == S_FALSE || FAILED(status)) return false;
        completed = true;
    }
    context->End(query.Get());
    submitted = true;
    completed = false;
    return true;
}

bool D3D11EventSync::poll(ID3D11DeviceContext *context, bool *complete) noexcept {
    if (!context || !query || !complete) return false;
    if (!submitted || completed) {
        *complete = completed;
        return true;
    }

    const HRESULT hr = context->GetData(query.Get(), nullptr, 0,
                                        D3D11_ASYNC_GETDATA_DONOTFLUSH);
    if (hr == S_FALSE) {
        *complete = false;
        return true;
    }
    if (FAILED(hr)) {
        *complete = false;
        return false;
    }

    completed = true;
    *complete = true;
    return true;
}

bool D3D11EventSync::wait(ID3D11DeviceContext *context) noexcept {
    if (!context || !query) return false;
    if (!submitted) return false;
    if (completed) return true;

    context->Flush();
    unsigned int pendingPolls = 0;
    for (;;) {
        bool complete = false;
        if (!poll(context, &complete)) return false;
        if (complete) return true;

        if (++pendingPolls < 64) {
            SwitchToThread();
        } else {
            Sleep(1);
        }
    }
}

bool D3D11TimestampQueryPool::create(
    D3D11DeviceContext *context, uint32_t queryCount) {
    if (!context || !context->isValid() || !queryCount) return false;

    deviceContext = context;
    timestamps.clear();
    results.assign(queryCount, 0);
    written.assign(queryCount, false);
    timestamps.resize(queryCount);

    D3D11_QUERY_DESC timestampDesc = {};
    timestampDesc.Query = D3D11_QUERY_TIMESTAMP;
    for (auto &query : timestamps) {
        if (FAILED(context->device->CreateQuery(&timestampDesc, &query)) || !query)
            return false;
    }

    D3D11_QUERY_DESC disjointDesc = {};
    disjointDesc.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
    if (FAILED(context->device->CreateQuery(&disjointDesc, &disjoint)) || !disjoint)
        return false;

    valid = true;
    return true;
}

bool D3D11TimestampQueryPool::beginRange(
    ID3D11DeviceContext *deferredContext, uint32_t first,
    uint32_t count) noexcept {
    if (!valid || !deferredContext || rangeActive || !count ||
        first >= timestamps.size() || count > timestamps.size() - first)
        return false;

    std::fill(written.begin() + first, written.begin() + first + count, false);
    std::fill(results.begin() + first, results.begin() + first + count, 0);
    activeFirst = first;
    activeCount = count;
    rangeActive = true;
    deferredContext->Begin(disjoint.Get());
    return true;
}

bool D3D11TimestampQueryPool::writeTimestamp(
    ID3D11DeviceContext *deferredContext, uint32_t index) noexcept {
    if (!valid || !deferredContext || !rangeActive ||
        index < activeFirst || index >= activeFirst + activeCount ||
        written[index])
        return false;

    deferredContext->End(timestamps[index].Get());
    written[index] = true;

    // End the disjoint interval only after every timestamp in the reset range
    // has been recorded. Do not assume callers write indices in ascending order.
    for (uint32_t i = activeFirst; i < activeFirst + activeCount; ++i) {
        if (!written[i]) return true;
    }
    deferredContext->End(disjoint.Get());
    rangeActive = false;
    return true;
}

void D3D11TimestampQueryPool::queryResults() {
    if (!valid || !deviceContext || rangeActive || !disjoint) return;

    std::lock_guard<std::mutex> lock(deviceContext->immediateContextMutex);
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjointData = {};
    HRESULT hr = deviceContext->immediateContext->GetData(
        disjoint.Get(), &disjointData, sizeof(disjointData),
        D3D11_ASYNC_GETDATA_DONOTFLUSH);
    if (hr != S_OK || disjointData.Disjoint || !disjointData.Frequency) return;

    for (uint32_t i = activeFirst; i < activeFirst + activeCount; ++i) {
        if (!written[i]) continue;
        UINT64 timestamp = 0;
        hr = deviceContext->immediateContext->GetData(
            timestamps[i].Get(), &timestamp, sizeof(timestamp),
            D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (hr != S_OK) continue;
        results[i] = static_cast<uint64_t>(
            static_cast<long double>(timestamp) * 1000000000.0L /
            static_cast<long double>(disjointData.Frequency));
    }
}

const uint64_t *D3D11TimestampQueryPool::getResults() const {
    return results.data();
}

uint32_t D3D11TimestampQueryPool::getCount() const {
    return static_cast<uint32_t>(results.size());
}

} // namespace plume
