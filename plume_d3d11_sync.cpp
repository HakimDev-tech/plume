// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#include "plume_d3d11_sync.h"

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

} // namespace plume
