// plume
// Copyright (c) 2024 renderbag and contributors. All rights reserved.
// Licensed under the MIT license. See LICENSE file for details.

#include "plume_d3d11_resources.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace plume {
namespace {

UINT bufferBindFlags(RenderBufferFlags flags) {
    UINT result = 0;
    if (flags & RenderBufferFlag::VERTEX) result |= D3D11_BIND_VERTEX_BUFFER;
    if (flags & RenderBufferFlag::INDEX) result |= D3D11_BIND_INDEX_BUFFER;
    if (flags & RenderBufferFlag::CONSTANT) result |= D3D11_BIND_CONSTANT_BUFFER;
    if (flags & (RenderBufferFlag::STORAGE | RenderBufferFlag::FORMATTED |
                 RenderBufferFlag::UNORDERED_ACCESS)) result |= D3D11_BIND_SHADER_RESOURCE;
    if (flags & RenderBufferFlag::UNORDERED_ACCESS) result |= D3D11_BIND_UNORDERED_ACCESS;
    return result;
}

UINT textureBindFlags(RenderTextureFlags flags) {
    UINT result = D3D11_BIND_SHADER_RESOURCE;
    if (flags & RenderTextureFlag::RENDER_TARGET) result |= D3D11_BIND_RENDER_TARGET;
    if (flags & RenderTextureFlag::DEPTH_TARGET) result |= D3D11_BIND_DEPTH_STENCIL;
    if (flags & (RenderTextureFlag::STORAGE | RenderTextureFlag::UNORDERED_ACCESS))
        result |= D3D11_BIND_UNORDERED_ACCESS;
    return result;
}

bool validTextureShape(const RenderTextureDesc &d) {
    if (!d.width || !d.height || !d.depth || !d.arraySize || !d.mipLevels)
        return false;
    switch (d.dimension) {
    case RenderTextureDimension::TEXTURE_1D: return d.height == 1 && d.depth == 1;
    case RenderTextureDimension::TEXTURE_2D: return d.depth == 1;
    case RenderTextureDimension::TEXTURE_3D: return d.arraySize == 1;
    default: return false;
    }
}

DXGI_FORMAT depthViewFormat(RenderFormat format) {
    switch (format) {
    case RenderFormat::D16_UNORM: return DXGI_FORMAT_D16_UNORM;
    case RenderFormat::D32_FLOAT: return DXGI_FORMAT_D32_FLOAT;
    case RenderFormat::D32_FLOAT_S8_UINT: return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}

} // namespace

DXGI_FORMAT D3D11ToDXGIFormat(RenderFormat format) noexcept {
    switch (format) {
    case RenderFormat::R32G32B32A32_TYPELESS: return DXGI_FORMAT_R32G32B32A32_TYPELESS;
    case RenderFormat::R32G32B32_TYPELESS: return DXGI_FORMAT_R32G32B32_TYPELESS;
    case RenderFormat::R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_TYPELESS;
    case RenderFormat::R32G32_TYPELESS: return DXGI_FORMAT_R32G32_TYPELESS;
    case RenderFormat::R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_TYPELESS;
    case RenderFormat::R16G16_TYPELESS: return DXGI_FORMAT_R16G16_TYPELESS;
    case RenderFormat::R32_TYPELESS: return DXGI_FORMAT_R32_TYPELESS;
    case RenderFormat::R8G8_TYPELESS: return DXGI_FORMAT_R8G8_TYPELESS;
    case RenderFormat::R16_TYPELESS: return DXGI_FORMAT_R16_TYPELESS;
    case RenderFormat::R8_TYPELESS: return DXGI_FORMAT_R8_TYPELESS;
    case RenderFormat::BC1_TYPELESS: return DXGI_FORMAT_BC1_TYPELESS;
    case RenderFormat::BC2_TYPELESS: return DXGI_FORMAT_BC2_TYPELESS;
    case RenderFormat::BC3_TYPELESS: return DXGI_FORMAT_BC3_TYPELESS;
    case RenderFormat::BC4_TYPELESS: return DXGI_FORMAT_BC4_TYPELESS;
    case RenderFormat::BC5_TYPELESS: return DXGI_FORMAT_BC5_TYPELESS;
    case RenderFormat::BC6H_TYPELESS: return DXGI_FORMAT_BC6H_TYPELESS;
    case RenderFormat::BC7_TYPELESS: return DXGI_FORMAT_BC7_TYPELESS;
    case RenderFormat::R32G32B32A32_FLOAT: return DXGI_FORMAT_R32G32B32A32_FLOAT;
    case RenderFormat::R32G32B32A32_UINT: return DXGI_FORMAT_R32G32B32A32_UINT;
    case RenderFormat::R32G32B32A32_SINT: return DXGI_FORMAT_R32G32B32A32_SINT;
    case RenderFormat::R32G32B32_FLOAT: return DXGI_FORMAT_R32G32B32_FLOAT;
    case RenderFormat::R32G32B32_UINT: return DXGI_FORMAT_R32G32B32_UINT;
    case RenderFormat::R32G32B32_SINT: return DXGI_FORMAT_R32G32B32_SINT;
    case RenderFormat::R16G16B16A16_FLOAT: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case RenderFormat::R16G16B16A16_UNORM: return DXGI_FORMAT_R16G16B16A16_UNORM;
    case RenderFormat::R16G16B16A16_UINT: return DXGI_FORMAT_R16G16B16A16_UINT;
    case RenderFormat::R16G16B16A16_SNORM: return DXGI_FORMAT_R16G16B16A16_SNORM;
    case RenderFormat::R16G16B16A16_SINT: return DXGI_FORMAT_R16G16B16A16_SINT;
    case RenderFormat::R32G32_FLOAT: return DXGI_FORMAT_R32G32_FLOAT;
    case RenderFormat::R32G32_UINT: return DXGI_FORMAT_R32G32_UINT;
    case RenderFormat::R32G32_SINT: return DXGI_FORMAT_R32G32_SINT;
    case RenderFormat::R8G8B8A8_UNORM: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case RenderFormat::R8G8B8A8_UINT: return DXGI_FORMAT_R8G8B8A8_UINT;
    case RenderFormat::R8G8B8A8_SNORM: return DXGI_FORMAT_R8G8B8A8_SNORM;
    case RenderFormat::R8G8B8A8_SINT: return DXGI_FORMAT_R8G8B8A8_SINT;
    case RenderFormat::B8G8R8A8_UNORM: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case RenderFormat::R16G16_FLOAT: return DXGI_FORMAT_R16G16_FLOAT;
    case RenderFormat::R16G16_UNORM: return DXGI_FORMAT_R16G16_UNORM;
    case RenderFormat::R16G16_UINT: return DXGI_FORMAT_R16G16_UINT;
    case RenderFormat::R16G16_SNORM: return DXGI_FORMAT_R16G16_SNORM;
    case RenderFormat::R16G16_SINT: return DXGI_FORMAT_R16G16_SINT;
    case RenderFormat::D32_FLOAT: return DXGI_FORMAT_R32_TYPELESS;
    case RenderFormat::D32_FLOAT_S8_UINT: return DXGI_FORMAT_R32G8X24_TYPELESS;
    case RenderFormat::R32_FLOAT: return DXGI_FORMAT_R32_FLOAT;
    case RenderFormat::R32_UINT: return DXGI_FORMAT_R32_UINT;
    case RenderFormat::R32_SINT: return DXGI_FORMAT_R32_SINT;
    case RenderFormat::R8G8_UNORM: return DXGI_FORMAT_R8G8_UNORM;
    case RenderFormat::R8G8_UINT: return DXGI_FORMAT_R8G8_UINT;
    case RenderFormat::R8G8_SNORM: return DXGI_FORMAT_R8G8_SNORM;
    case RenderFormat::R8G8_SINT: return DXGI_FORMAT_R8G8_SINT;
    case RenderFormat::D16_UNORM: return DXGI_FORMAT_R16_TYPELESS;
    case RenderFormat::R16_FLOAT: return DXGI_FORMAT_R16_FLOAT;
    case RenderFormat::R16_UNORM: return DXGI_FORMAT_R16_UNORM;
    case RenderFormat::R16_UINT: return DXGI_FORMAT_R16_UINT;
    case RenderFormat::R16_SNORM: return DXGI_FORMAT_R16_SNORM;
    case RenderFormat::R16_SINT: return DXGI_FORMAT_R16_SINT;
    case RenderFormat::R8_UNORM: return DXGI_FORMAT_R8_UNORM;
    case RenderFormat::R8_UINT: return DXGI_FORMAT_R8_UINT;
    case RenderFormat::R8_SNORM: return DXGI_FORMAT_R8_SNORM;
    case RenderFormat::R8_SINT: return DXGI_FORMAT_R8_SINT;
    case RenderFormat::B5G6R5_UNORM: return DXGI_FORMAT_B5G6R5_UNORM;
    case RenderFormat::B5G5R5A1_UNORM: return DXGI_FORMAT_B5G5R5A1_UNORM;
    case RenderFormat::BC1_UNORM: return DXGI_FORMAT_BC1_UNORM;
    case RenderFormat::BC1_UNORM_SRGB: return DXGI_FORMAT_BC1_UNORM_SRGB;
    case RenderFormat::BC2_UNORM: return DXGI_FORMAT_BC2_UNORM;
    case RenderFormat::BC2_UNORM_SRGB: return DXGI_FORMAT_BC2_UNORM_SRGB;
    case RenderFormat::BC3_UNORM: return DXGI_FORMAT_BC3_UNORM;
    case RenderFormat::BC3_UNORM_SRGB: return DXGI_FORMAT_BC3_UNORM_SRGB;
    case RenderFormat::BC4_UNORM: return DXGI_FORMAT_BC4_UNORM;
    case RenderFormat::BC4_SNORM: return DXGI_FORMAT_BC4_SNORM;
    case RenderFormat::BC5_UNORM: return DXGI_FORMAT_BC5_UNORM;
    case RenderFormat::BC5_SNORM: return DXGI_FORMAT_BC5_SNORM;
    case RenderFormat::BC6H_UF16: return DXGI_FORMAT_BC6H_UF16;
    case RenderFormat::BC6H_SF16: return DXGI_FORMAT_BC6H_SF16;
    case RenderFormat::BC7_UNORM: return DXGI_FORMAT_BC7_UNORM;
    case RenderFormat::BC7_UNORM_SRGB: return DXGI_FORMAT_BC7_UNORM_SRGB;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}

D3D11Buffer::D3D11Buffer(D3D11DeviceContext *ctx, const RenderBufferDesc &bufferDesc,
                         const void *initialData)
    : context(ctx), desc(bufferDesc) {
    if (!context || !context->isValid() || !desc.size ||
        desc.size > std::numeric_limits<UINT>::max()) {
        error = "Invalid device or buffer size (D3D11 ByteWidth must fit UINT).";
        return;
    }

    D3D11_BUFFER_DESC native = {};
    native.ByteWidth = static_cast<UINT>(desc.size);
    native.BindFlags = bufferBindFlags(desc.flags);
    native.StructureByteStride = 0;

    switch (desc.heapType) {
    case RenderHeapType::DEFAULT:
        native.Usage = D3D11_USAGE_DEFAULT;
        break;
    case RenderHeapType::UPLOAD:
        native.Usage = D3D11_USAGE_DYNAMIC;
        native.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        break;
    case RenderHeapType::GPU_UPLOAD:
        error = "GPU_UPLOAD heaps have no D3D11 equivalent.";
        return;
    case RenderHeapType::READBACK:
        native.Usage = D3D11_USAGE_STAGING;
        native.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        native.BindFlags = 0;
        break;
    default:
        error = "Unsupported D3D11 buffer heap type.";
        return;
    }

    const bool hasConstantUsage = (desc.flags & RenderBufferFlag::CONSTANT) != 0;
    if (hasConstantUsage &&
        ((native.ByteWidth % 16 != 0) ||
         (desc.flags & (RenderBufferFlag::STORAGE | RenderBufferFlag::FORMATTED |
                        RenderBufferFlag::UNORDERED_ACCESS)) ||
         desc.heapType == RenderHeapType::READBACK)) {
        error = "D3D11 constant buffers require 16-byte alignment and cannot use storage/UAV/readback flags.";
        return;
    }
    if (desc.flags & (RenderBufferFlag::FORMATTED | RenderBufferFlag::DEVICE_ADDRESSABLE |
                      RenderBufferFlag::ACCELERATION_STRUCTURE |
                      RenderBufferFlag::ACCELERATION_STRUCTURE_INPUT |
                      RenderBufferFlag::ACCELERATION_STRUCTURE_SCRATCH |
                      RenderBufferFlag::SHADER_BINDING_TABLE)) {
        error = "Requested buffer flags include a feature not implemented by this D3D11 resource wrapper.";
        return;
    }
    if (desc.flags & (RenderBufferFlag::STORAGE | RenderBufferFlag::UNORDERED_ACCESS)) {
        if (desc.heapType != RenderHeapType::DEFAULT) {
            error = "Raw SRV/UAV buffers require DEFAULT heap usage in D3D11.";
            return;
        }
        if (desc.size % 4 != 0) {
            error = "Raw byte-address buffers require a size divisible by four.";
            return;
        }
        native.MiscFlags |= D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    }

    if (desc.heapType == RenderHeapType::UPLOAD) {
        uploadData.resize(static_cast<size_t>(desc.size));
        if (initialData) std::memcpy(uploadData.data(), initialData, uploadData.size());
    }

    // D3D11 forbids combining CONSTANT_BUFFER with vertex/index/SRV bind flags.
    // Keep the logical RHI buffer as the vertex/index/copy resource and create
    // independent 64-KiB CBV pages for root descriptors and constant ranges.
    UINT primaryBindFlags = native.BindFlags &
        ~static_cast<UINT>(D3D11_BIND_CONSTANT_BUFFER);
    // D3D11 dynamic buffers need a GPU binding role. A logical upload buffer
    // used only as a texture footprint still gets a harmless vertex-buffer bind.
    if (desc.heapType == RenderHeapType::UPLOAD && primaryBindFlags == 0)
        primaryBindFlags = D3D11_BIND_VERTEX_BUFFER;
    native.BindFlags = primaryBindFlags;
    D3D11_SUBRESOURCE_DATA data = {};
    data.pSysMem = initialData;
    const HRESULT hr = context->device->CreateBuffer(
        &native, initialData ? &data : nullptr, &resource);
    if (FAILED(hr) || !resource) {
        error = "ID3D11Device::CreateBuffer failed (HRESULT=" +
            std::to_string(static_cast<unsigned long>(hr)) + ").";
        return;
    }

    if (hasConstantUsage) {
        constexpr uint64_t pageSize = 65536;
        const uint64_t pageCount = (desc.size + pageSize - 1) / pageSize;
        constantPages.resize(static_cast<size_t>(pageCount));
        // DEFAULT buffers with initial data need their CBV pages populated
        // immediately. UPLOAD pages are created lazily when a command list
        // first references a page, avoiding hundreds of unused 64-KiB buffers.
        if (desc.heapType != RenderHeapType::UPLOAD) {
            for (uint64_t page = 0; page < pageCount; ++page) {
                const uint64_t pageOffset = page * pageSize;
                const UINT byteWidth = static_cast<UINT>(
                    std::min<uint64_t>(pageSize, desc.size - pageOffset));
                D3D11_BUFFER_DESC constantDesc = {};
                constantDesc.ByteWidth = byteWidth;
                constantDesc.Usage = native.Usage;
                constantDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                constantDesc.CPUAccessFlags = native.CPUAccessFlags;
                D3D11_SUBRESOURCE_DATA constantData = {};
                constantData.pSysMem = initialData
                    ? static_cast<const uint8_t *>(initialData) + pageOffset : nullptr;
                const HRESULT pageHr = context->device->CreateBuffer(
                    &constantDesc, initialData ? &constantData : nullptr,
                    &constantPages[static_cast<size_t>(page)]);
                if (FAILED(pageHr) || !constantPages[static_cast<size_t>(page)]) {
                    error = "Creating a D3D11 64-KiB constant-buffer page failed (HRESULT=" +
                        std::to_string(static_cast<unsigned long>(pageHr)) + ").";
                    constantPages.clear();
                    resource.Reset();
                    return;
                }
            }
        }
    }
    valid = true;
}

void *D3D11Buffer::map(uint32_t subresource, const RenderRange *) {
    if (!valid || !context || !context->immediateContext ||
        desc.heapType == RenderHeapType::DEFAULT) return nullptr;
    if (desc.heapType == RenderHeapType::UPLOAD) {
        if (uploadMapped || uploadData.size() != desc.size) return nullptr;
        uploadMapped = true;
        return uploadData.data();
    }
    readbackMapLock = std::unique_lock<std::mutex>(context->immediateContextMutex);
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context->immediateContext->Map(resource.Get(), subresource,
                                               D3D11_MAP_READ, 0, &mapped))) {
        readbackMapLock.unlock();
        return nullptr;
    }
    return mapped.pData;
}

bool D3D11Buffer::flushUploadData(ID3D11DeviceContext *recordingContext) noexcept {
    if (!valid || !context || !context->immediateContext ||
        desc.heapType != RenderHeapType::UPLOAD ||
        uploadData.size() != desc.size || uploadMapped) return false;
    ID3D11DeviceContext *target = recordingContext
        ? recordingContext : context->immediateContext.Get();
    std::unique_lock<std::mutex> lock(context->immediateContextMutex, std::defer_lock);
    if (target == context->immediateContext.Get()) lock.lock();
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(target->Map(resource.Get(), 0,
            D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    std::memcpy(mapped.pData, uploadData.data(), uploadData.size());
    target->Unmap(resource.Get(), 0);
    return true;
}

bool D3D11Buffer::flushConstantPage(
    uint32_t pageIndex, ID3D11DeviceContext *recordingContext) noexcept {
    if (!valid || !context || !context->immediateContext ||
        desc.heapType != RenderHeapType::UPLOAD ||
        pageIndex >= constantPages.size() || uploadData.size() != desc.size ||
        uploadMapped)
        return false;
    constexpr uint64_t pageSize = 65536;
    const uint64_t offset = static_cast<uint64_t>(pageIndex) * pageSize;
    const size_t byteCount = static_cast<size_t>(
        std::min<uint64_t>(pageSize, desc.size - offset));
    ID3D11DeviceContext *target = recordingContext
        ? recordingContext : context->immediateContext.Get();
    std::unique_lock<std::mutex> lock(context->immediateContextMutex, std::defer_lock);
    if (target == context->immediateContext.Get()) lock.lock();
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(target->Map(constantPages[pageIndex].Get(), 0,
            D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    std::memcpy(mapped.pData, uploadData.data() + offset, byteCount);
    target->Unmap(constantPages[pageIndex].Get(), 0);
    return true;
}

ID3D11Buffer *D3D11Buffer::getConstantPage(
    uint64_t offset, UINT &firstConstant, UINT &numConstants,
    uint32_t &pageIndex) noexcept {
    if (!valid || constantPages.empty() || offset >= desc.size || (offset & 15u))
        return nullptr;
    constexpr uint64_t pageSize = 65536;
    pageIndex = static_cast<uint32_t>(offset / pageSize);
    const uint64_t pageOffset = offset % pageSize;
    const uint64_t pageBytes = std::min<uint64_t>(pageSize, desc.size -
        static_cast<uint64_t>(pageIndex) * pageSize);
    firstConstant = static_cast<UINT>(pageOffset / 16u);
    numConstants = static_cast<UINT>((pageBytes - pageOffset) / 16u);
    if (pageIndex >= constantPages.size() || !numConstants ||
        numConstants > D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT) return nullptr;
    if (!constantPages[pageIndex]) {
        if (desc.heapType != RenderHeapType::UPLOAD) return nullptr;
        D3D11_BUFFER_DESC native = {};
        native.ByteWidth = static_cast<UINT>(pageBytes);
        native.Usage = D3D11_USAGE_DYNAMIC;
        native.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        native.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(context->device->CreateBuffer(
                &native, nullptr, &constantPages[pageIndex]))) return nullptr;
    }
    return constantPages[pageIndex].Get();
}

void D3D11Buffer::unmap(uint32_t subresource, const RenderRange *) {
    if (!valid || !context || !context->immediateContext ||
        desc.heapType == RenderHeapType::DEFAULT) return;
    if (desc.heapType == RenderHeapType::READBACK) {
        if (!readbackMapLock.owns_lock()) return;
        context->immediateContext->Unmap(resource.Get(), subresource);
        readbackMapLock.unlock();
        return;
    }
    if (desc.heapType == RenderHeapType::UPLOAD) {
        if (!uploadMapped) return;
        flushUploadData();
        for (uint32_t page = 0; page < constantPages.size(); ++page) {
            if (constantPages[page]) flushConstantPage(page);
        }
        uploadMapped = false;
    }
}

std::unique_ptr<RenderBufferFormattedView> D3D11Buffer::createBufferFormattedView(RenderFormat) {
    return nullptr;
}

void D3D11Buffer::setName(const std::string &name) {
    if (resource) resource->SetPrivateData(WKPDID_D3DDebugObjectName,
        static_cast<UINT>(name.size()), name.data());
    for (auto &page : constantPages) {
        if (page) page->SetPrivateData(WKPDID_D3DDebugObjectName,
            static_cast<UINT>(name.size()), name.data());
    }
}

D3D11Texture::D3D11Texture(D3D11DeviceContext *ctx, const RenderTextureDesc &textureDesc)
    : context(ctx), desc(textureDesc) {
    if (!context || !context->isValid() || !validTextureShape(desc)) {
        error = "Invalid D3D11 device or texture dimensions.";
        return;
    }
    const DXGI_FORMAT format = D3D11ToDXGIFormat(desc.format);
    if (format == DXGI_FORMAT_UNKNOWN) {
        error = "Texture format has no D3D11 DXGI mapping.";
        return;
    }
    if (desc.textureArrangement != RenderTextureArrangement::UNKNOWN ||
        ((desc.flags & RenderTextureFlag::CUBE) && desc.dimension != RenderTextureDimension::TEXTURE_2D) ||
        ((desc.flags & RenderTextureFlag::DEPTH_TARGET) &&
         (desc.flags & (RenderTextureFlag::RENDER_TARGET | RenderTextureFlag::UNORDERED_ACCESS)))) {
        error = "Unsupported texture arrangement or incompatible depth/cube usage flags.";
        return;
    }
    const UINT samples = desc.multisampling.sampleCount;
    if (samples != 1 && samples != 2 && samples != 4 && samples != 8) {
        error = "Unsupported D3D11 sample count.";
        return;
    }
    if (samples > 1 && desc.mipLevels != 1) {
        error = "Multisampled D3D11 textures must have exactly one mip level.";
        return;
    }
    if (desc.dimension != RenderTextureDimension::TEXTURE_2D && samples != 1) {
        error = "D3D11 multisampling is supported only for 2D textures.";
        return;
    }

    const UINT bindFlags = textureBindFlags(desc.flags);
    HRESULT hr = E_INVALIDARG;
    if (desc.dimension == RenderTextureDimension::TEXTURE_1D) {
        D3D11_TEXTURE1D_DESC native = {};
        native.Width = desc.width;
        native.MipLevels = desc.mipLevels;
        native.ArraySize = desc.arraySize;
        native.Format = format;
        native.Usage = D3D11_USAGE_DEFAULT;
        native.BindFlags = bindFlags;
        hr = context->device->CreateTexture1D(&native, nullptr, &texture1D);
        resource = texture1D;
    } else if (desc.dimension == RenderTextureDimension::TEXTURE_2D) {
        D3D11_TEXTURE2D_DESC native = {};
        native.Width = desc.width;
        native.Height = desc.height;
        native.MipLevels = desc.mipLevels;
        native.ArraySize = desc.arraySize;
        native.Format = format;
        native.SampleDesc.Count = samples;
        native.SampleDesc.Quality = 0;
        native.Usage = D3D11_USAGE_DEFAULT;
        native.BindFlags = bindFlags;
        if (desc.flags & RenderTextureFlag::CUBE) {
            if (desc.arraySize < 6 || desc.arraySize % 6 != 0) {
                error = "Cube textures require an array size divisible by six.";
                return;
            }
            native.MiscFlags |= D3D11_RESOURCE_MISC_TEXTURECUBE;
        }
        hr = context->device->CreateTexture2D(&native, nullptr, &texture2D);
        resource = texture2D;
    } else {
        D3D11_TEXTURE3D_DESC native = {};
        native.Width = desc.width;
        native.Height = desc.height;
        native.Depth = desc.depth;
        native.MipLevels = desc.mipLevels;
        native.Format = format;
        native.Usage = D3D11_USAGE_DEFAULT;
        native.BindFlags = bindFlags;
        hr = context->device->CreateTexture3D(&native, nullptr, &texture3D);
        resource = texture3D;
    }
    if (FAILED(hr) || !resource) {
        error = "D3D11 texture creation failed (HRESULT=" +
            std::to_string(static_cast<unsigned long>(hr)) + ").";
        return;
    }
    valid = true;
}

D3D11Texture::D3D11Texture(D3D11DeviceContext *ctx,
                                   ID3D11Texture2D *externalTexture,
                                   RenderFormat textureFormat)
    : context(ctx) {
    if (!context || !context->isValid() || !externalTexture ||
        D3D11ToDXGIFormat(textureFormat) == DXGI_FORMAT_UNKNOWN) {
        error = "Invalid external D3D11 texture supplied for wrapping.";
        return;
    }

    D3D11_TEXTURE2D_DESC native = {};
    externalTexture->GetDesc(&native);
    if (native.SampleDesc.Count != 1 ||
        native.Format != D3D11ToDXGIFormat(textureFormat) ||
        !(native.BindFlags & D3D11_BIND_RENDER_TARGET)) {
        error = "External swapchain texture must be single-sampled and render-target compatible.";
        return;
    }

    desc.dimension = RenderTextureDimension::TEXTURE_2D;
    desc.width = native.Width;
    desc.height = native.Height;
    desc.depth = 1;
    desc.mipLevels = native.MipLevels;
    desc.arraySize = native.ArraySize;
    desc.multisampling.sampleCount = native.SampleDesc.Count;
    desc.format = textureFormat;
    desc.flags = RenderTextureFlag::RENDER_TARGET;

    texture2D = externalTexture;
    resource = texture2D;
    valid = true;
}

std::unique_ptr<RenderTextureView> D3D11Texture::createTextureView(
    const RenderTextureViewDesc &viewDesc) const {
    auto view = std::make_unique<D3D11TextureView>(this, viewDesc);
    if (!view->valid) return nullptr;
    return view;
}

void D3D11Texture::setName(const std::string &name) {
    if (!resource) return;
    resource->SetPrivateData(WKPDID_D3DDebugObjectName,
        static_cast<UINT>(name.size()), name.data());
}

D3D11TextureView::D3D11TextureView(const D3D11Texture *textureResource,
                                   const RenderTextureViewDesc &viewDesc)
    : texture(textureResource), desc(viewDesc) {
    if (!texture || !texture->valid || !texture->context) {
        error = "Invalid texture supplied to D3D11 texture view.";
        return;
    }
    const RenderTextureDesc &td = texture->desc;
    const DXGI_FORMAT format = D3D11ToDXGIFormat(
        desc.format == RenderFormat::UNKNOWN ? td.format : desc.format);
    if (format == DXGI_FORMAT_UNKNOWN) {
        error = "Texture-view format has no DXGI mapping.";
        return;
    }
    if (desc.dimension != RenderTextureDimensionToView(td.dimension) &&
        !(desc.dimension == RenderTextureViewDimension::TEXTURE_CUBE &&
          td.dimension == RenderTextureDimension::TEXTURE_2D &&
          (td.flags & RenderTextureFlag::CUBE))) {
        error = "Requested texture-view dimension does not match the resource.";
        return;
    }
    const UINT mostDetailedMip = desc.mipSlice;
    const UINT arrayIndex = desc.arrayIndex;
    const UINT arraySize = desc.arraySize == UINT32_MAX
        ? (arrayIndex <= td.arraySize ? td.arraySize - arrayIndex : 0)
        : desc.arraySize;
    if (!arraySize || arrayIndex >= td.arraySize || arraySize > td.arraySize - arrayIndex) {
        error = "Texture-view array range is out of bounds.";
        return;
    }
    const UINT mipLevels = desc.mipLevels == UINT32_MAX
        ? td.mipLevels - std::min(td.mipLevels, mostDetailedMip)
        : desc.mipLevels;
    if (mostDetailedMip >= td.mipLevels || !mipLevels ||
        mostDetailedMip + mipLevels > td.mipLevels) {
        error = "Texture-view mip range is out of bounds.";
        return;
    }

    HRESULT hr = S_OK;
    if (td.flags & RenderTextureFlag::DEPTH_TARGET) {
        D3D11_DEPTH_STENCIL_VIEW_DESC native = {};
        native.Format = depthViewFormat(td.format);
        if (native.Format == DXGI_FORMAT_UNKNOWN) {
            error = "Unsupported depth-stencil view format.";
            return;
        }
        if (td.dimension == RenderTextureDimension::TEXTURE_2D) {
            if (td.multisampling.sampleCount > 1) {
                if (td.arraySize > 1) {
                    native.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY;
                    native.Texture2DMSArray.FirstArraySlice = arrayIndex;
                    native.Texture2DMSArray.ArraySize = arraySize;
                } else {
                    native.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
                }
            } else if (td.arraySize > 1) {
                native.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
                native.Texture2DArray.MipSlice = mostDetailedMip;
                native.Texture2DArray.FirstArraySlice = arrayIndex;
                native.Texture2DArray.ArraySize = arraySize;
            } else {
                native.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
                native.Texture2D.MipSlice = mostDetailedMip;
            }
        } else {
            error = "D3D11 depth views currently support 2D textures only.";
            return;
        }
        hr = texture->context->device->CreateDepthStencilView(
            texture->resource.Get(), &native, &dsv);
    } else if (td.flags & RenderTextureFlag::RENDER_TARGET) {
        D3D11_RENDER_TARGET_VIEW_DESC native = {};
        native.Format = format;
        if (td.dimension == RenderTextureDimension::TEXTURE_2D) {
            if (td.multisampling.sampleCount > 1) {
                if (td.arraySize > 1) {
                    native.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY;
                    native.Texture2DMSArray.FirstArraySlice = arrayIndex;
                    native.Texture2DMSArray.ArraySize = arraySize;
                } else {
                    native.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS;
                }
            } else if (td.arraySize > 1) {
                native.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                native.Texture2DArray.MipSlice = mostDetailedMip;
                native.Texture2DArray.FirstArraySlice = arrayIndex;
                native.Texture2DArray.ArraySize = arraySize;
            } else {
                native.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
                native.Texture2D.MipSlice = mostDetailedMip;
            }
        } else if (td.dimension == RenderTextureDimension::TEXTURE_1D) {
            if (td.arraySize > 1) {
                native.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE1DARRAY;
                native.Texture1DArray.MipSlice = mostDetailedMip;
                native.Texture1DArray.FirstArraySlice = arrayIndex;
                native.Texture1DArray.ArraySize = arraySize;
            } else {
                native.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE1D;
                native.Texture1D.MipSlice = mostDetailedMip;
            }
        } else {
            native.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE3D;
            native.Texture3D.MipSlice = mostDetailedMip;
            native.Texture3D.FirstWSlice = 0;
            native.Texture3D.WSize = td.depth;
        }
        hr = texture->context->device->CreateRenderTargetView(
            texture->resource.Get(), &native, &rtv);
    } else {
        D3D11_SHADER_RESOURCE_VIEW_DESC native = {};
        native.Format = format;
        if (td.dimension == RenderTextureDimension::TEXTURE_1D) {
            native.ViewDimension = td.arraySize > 1
                ? D3D11_SRV_DIMENSION_TEXTURE1DARRAY : D3D11_SRV_DIMENSION_TEXTURE1D;
            if (td.arraySize > 1) {
                native.Texture1DArray.MostDetailedMip = mostDetailedMip;
                native.Texture1DArray.MipLevels = mipLevels;
                native.Texture1DArray.FirstArraySlice = arrayIndex;
                native.Texture1DArray.ArraySize = arraySize;
            } else {
                native.Texture1D.MostDetailedMip = mostDetailedMip;
                native.Texture1D.MipLevels = mipLevels;
            }
        } else if (td.dimension == RenderTextureDimension::TEXTURE_2D) {
            if (td.multisampling.sampleCount > 1) {
                if (td.arraySize > 1) {
                    native.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY;
                    native.Texture2DMSArray.FirstArraySlice = arrayIndex;
                    native.Texture2DMSArray.ArraySize = arraySize;
                } else {
                    native.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
                }
            } else if (td.flags & RenderTextureFlag::CUBE) {
                if (arraySize >= 12) {
                    native.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
                    native.TextureCubeArray.MostDetailedMip = mostDetailedMip;
                    native.TextureCubeArray.MipLevels = mipLevels;
                    native.TextureCubeArray.First2DArrayFace = arrayIndex;
                    native.TextureCubeArray.NumCubes = arraySize / 6;
                } else {
                    native.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
                    native.TextureCube.MostDetailedMip = mostDetailedMip;
                    native.TextureCube.MipLevels = mipLevels;
                }
            } else if (td.arraySize > 1) {
                native.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
                native.Texture2DArray.MostDetailedMip = mostDetailedMip;
                native.Texture2DArray.MipLevels = mipLevels;
                native.Texture2DArray.FirstArraySlice = arrayIndex;
                native.Texture2DArray.ArraySize = arraySize;
            } else {
                native.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                native.Texture2D.MostDetailedMip = mostDetailedMip;
                native.Texture2D.MipLevels = mipLevels;
            }
        } else {
            native.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
            native.Texture3D.MostDetailedMip = mostDetailedMip;
            native.Texture3D.MipLevels = mipLevels;
        }
        hr = texture->context->device->CreateShaderResourceView(
            texture->resource.Get(), &native, &srv);
    }
    if (FAILED(hr)) {
        error = "D3D11 texture-view creation failed (HRESULT=" +
            std::to_string(static_cast<unsigned long>(hr)) + ").";
        return;
    }

    // Render-target/depth resources can also be sampled; create the SRV separately.
    if (td.flags & (RenderTextureFlag::RENDER_TARGET | RenderTextureFlag::DEPTH_TARGET)) {
        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
        srvDesc.Format = RenderFormatIsDepth(td.format)
            ? (td.format == RenderFormat::D16_UNORM ? DXGI_FORMAT_R16_UNORM :
               td.format == RenderFormat::D32_FLOAT_S8_UINT ? DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS : DXGI_FORMAT_R32_FLOAT)
            : format;
        if (td.dimension == RenderTextureDimension::TEXTURE_2D) {
            if (td.multisampling.sampleCount > 1) {
                if (td.arraySize > 1) {
                    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY;
                    srvDesc.Texture2DMSArray.FirstArraySlice = arrayIndex;
                    srvDesc.Texture2DMSArray.ArraySize = arraySize;
                } else {
                    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
                }
            } else if (td.arraySize > 1) {
                srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
                srvDesc.Texture2DArray.MostDetailedMip = mostDetailedMip;
                srvDesc.Texture2DArray.MipLevels = mipLevels;
                srvDesc.Texture2DArray.FirstArraySlice = arrayIndex;
                srvDesc.Texture2DArray.ArraySize = arraySize;
            } else {
                srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                srvDesc.Texture2D.MostDetailedMip = mostDetailedMip;
                srvDesc.Texture2D.MipLevels = mipLevels;
            }
            const HRESULT srvHr = texture->context->device->CreateShaderResourceView(
                texture->resource.Get(), &srvDesc, &srv);
            if (FAILED(srvHr)) {
                error = "CreateShaderResourceView failed for render/depth target.";
                return;
            }
        }
    }

    if (td.flags & (RenderTextureFlag::STORAGE | RenderTextureFlag::UNORDERED_ACCESS)) {
        if (td.multisampling.sampleCount > 1) {
            error = "D3D11 UAV views do not support multisampled textures.";
            return;
        }
        D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
        uavDesc.Format = format;
        if (td.dimension == RenderTextureDimension::TEXTURE_1D) {
            uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE1D;
            uavDesc.Texture1D.MipSlice = mostDetailedMip;
        } else if (td.dimension == RenderTextureDimension::TEXTURE_2D) {
            uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
            uavDesc.Texture2D.MipSlice = mostDetailedMip;
        } else {
            uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE3D;
            uavDesc.Texture3D.MipSlice = mostDetailedMip;
            uavDesc.Texture3D.FirstWSlice = 0;
            uavDesc.Texture3D.WSize = td.depth;
        }
        const HRESULT uavHr = texture->context->device->CreateUnorderedAccessView(
            texture->resource.Get(), &uavDesc, &uav);
        if (FAILED(uavHr)) {
            error = "CreateUnorderedAccessView failed for texture.";
            return;
        }
    }
    valid = true;
}

D3D11Framebuffer::D3D11Framebuffer(D3D11DeviceContext *ctx,
                                   const RenderFramebufferDesc &framebufferDesc)
    : context(ctx), depthReadOnly(framebufferDesc.depthAttachmentReadOnly) {
    if (!context || !context->isValid() ||
        framebufferDesc.colorAttachmentsCount > D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT ||
        (framebufferDesc.colorAttachmentsCount && !framebufferDesc.colorAttachments)) {
        error = "Invalid D3D11 framebuffer arguments.";
        return;
    }

    auto validateSize = [&](const D3D11Texture *texture) {
        if (!texture || !texture->valid || texture->context != context ||
            texture->desc.dimension != RenderTextureDimension::TEXTURE_2D)
            return false;
        if (width == 0 && height == 0) {
            width = texture->desc.width;
            height = texture->desc.height;
        }
        return width == texture->desc.width && height == texture->desc.height;
    };

    for (uint32_t i = 0; i < framebufferDesc.colorAttachmentsCount; ++i) {
        auto *texture = dynamic_cast<const D3D11Texture *>(framebufferDesc.colorAttachments[i]);
        if (!validateSize(texture) || !(texture->desc.flags & RenderTextureFlag::RENDER_TARGET)) {
            error = "Framebuffer color attachment is invalid, mismatched, or lacks RENDER_TARGET usage.";
            return;
        }
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
        if (framebufferDesc.colorAttachmentViews && framebufferDesc.colorAttachmentViews[i]) {
            auto *view = dynamic_cast<const D3D11TextureView *>(framebufferDesc.colorAttachmentViews[i]);
            if (!view || !view->valid || !view->rtv || view->texture != texture) {
                error = "Framebuffer color attachment view is invalid or belongs to another texture.";
                return;
            }
            target = view->rtv;
        } else {
            const HRESULT hr = context->device->CreateRenderTargetView(texture->resource.Get(), nullptr, &target);
            if (FAILED(hr)) {
                error = "CreateRenderTargetView failed for framebuffer color attachment.";
                return;
            }
        }
        colorViews.emplace_back(std::move(target));
    }

    if (framebufferDesc.depthAttachment) {
        auto *texture = dynamic_cast<const D3D11Texture *>(framebufferDesc.depthAttachment);
        if (!validateSize(texture) || !(texture->desc.flags & RenderTextureFlag::DEPTH_TARGET)) {
            error = "Framebuffer depth attachment is invalid, mismatched, or lacks DEPTH_TARGET usage.";
            return;
        }
        depthFormat = texture->desc.format;
        if (framebufferDesc.depthAttachmentView) {
            auto *view = dynamic_cast<const D3D11TextureView *>(framebufferDesc.depthAttachmentView);
            if (!view || !view->valid || !view->dsv || view->texture != texture) {
                error = "Framebuffer depth attachment view is invalid or belongs to another texture.";
                return;
            }
            D3D11_DEPTH_STENCIL_VIEW_DESC viewDesc = {};
            view->dsv->GetDesc(&viewDesc);
            if (depthReadOnly && !(viewDesc.Flags & D3D11_DSV_READ_ONLY_DEPTH)) {
                error = "Read-only depth attachment requires a read-only DSV.";
                return;
            }
            depthView = view->dsv;
        } else {
            D3D11_DEPTH_STENCIL_VIEW_DESC viewDesc = {};
            viewDesc.Format = depthViewFormat(texture->desc.format);
            if (texture->desc.multisampling.sampleCount > 1) {
                viewDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
            } else {
                viewDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
                viewDesc.Texture2D.MipSlice = 0;
            }
            if (depthReadOnly) {
                viewDesc.Flags |= D3D11_DSV_READ_ONLY_DEPTH;
                if (RenderFormatIsStencil(texture->desc.format))
                    viewDesc.Flags |= D3D11_DSV_READ_ONLY_STENCIL;
            }
            const HRESULT hr = context->device->CreateDepthStencilView(
                texture->resource.Get(), &viewDesc, &depthView);
            if (FAILED(hr)) {
                error = "CreateDepthStencilView failed for framebuffer depth attachment.";
                return;
            }
        }
    }

    if (colorViews.empty() && !depthView) {
        error = "D3D11 framebuffer requires at least one attachment.";
        return;
    }
    valid = true;
}

D3D11Sampler::D3D11Sampler(D3D11DeviceContext *deviceContext, const RenderSamplerDesc &src)
    : context(deviceContext) {
    auto *context = deviceContext;
    if (!context || !context->isValid()) {
        error = "Invalid D3D11 device for sampler creation.";
        return;
    }
    auto address = [](RenderTextureAddressMode mode) {
        switch (mode) {
        case RenderTextureAddressMode::WRAP: return D3D11_TEXTURE_ADDRESS_WRAP;
        case RenderTextureAddressMode::MIRROR: return D3D11_TEXTURE_ADDRESS_MIRROR;
        case RenderTextureAddressMode::CLAMP: return D3D11_TEXTURE_ADDRESS_CLAMP;
        case RenderTextureAddressMode::BORDER: return D3D11_TEXTURE_ADDRESS_BORDER;
        case RenderTextureAddressMode::MIRROR_ONCE: return D3D11_TEXTURE_ADDRESS_MIRROR_ONCE;
        default: return D3D11_TEXTURE_ADDRESS_CLAMP;
        }
    };
    auto comparisonFunc = [](RenderComparisonFunction value) {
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
    };
    D3D11_SAMPLER_DESC desc = {};
    if (src.anisotropyEnabled) {
        desc.Filter = src.comparisonEnabled
            ? D3D11_FILTER_COMPARISON_ANISOTROPIC : D3D11_FILTER_ANISOTROPIC;
    } else {
        const bool linearMin = src.minFilter == RenderFilter::LINEAR;
        const bool linearMag = src.magFilter == RenderFilter::LINEAR;
        const bool linearMip = src.mipmapMode == RenderMipmapMode::LINEAR;
        if (src.comparisonEnabled) {
            if (linearMin && linearMag && linearMip) desc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR;
            else if (!linearMin && !linearMag && !linearMip) desc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_MIP_POINT;
            else if (linearMin && linearMag) desc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
            else if (!linearMin && !linearMag) desc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_POINT_MIP_LINEAR;
            else if (linearMin) desc.Filter = D3D11_FILTER_COMPARISON_MIN_LINEAR_MAG_POINT_MIP_LINEAR;
            else desc.Filter = D3D11_FILTER_COMPARISON_MIN_POINT_MAG_LINEAR_MIP_POINT;
        } else {
            if (linearMin && linearMag && linearMip) desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            else if (!linearMin && !linearMag && !linearMip) desc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
            else if (linearMin && linearMag) desc.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
            else if (!linearMin && !linearMag) desc.Filter = D3D11_FILTER_MIN_MAG_POINT_MIP_LINEAR;
            else if (linearMin) desc.Filter = D3D11_FILTER_MIN_LINEAR_MAG_POINT_MIP_LINEAR;
            else desc.Filter = D3D11_FILTER_MIN_POINT_MAG_LINEAR_MIP_POINT;
        }
    }
    desc.AddressU = address(src.addressU);
    desc.AddressV = address(src.addressV);
    desc.AddressW = address(src.addressW);
    desc.MipLODBias = src.mipLODBias;
    desc.MaxAnisotropy = src.anisotropyEnabled ? std::max(1u, std::min(16u, src.maxAnisotropy)) : 1u;
    desc.ComparisonFunc = comparisonFunc(src.comparisonFunc);
    switch (src.borderColor) {
    case RenderBorderColor::TRANSPARENT_BLACK: break;
    case RenderBorderColor::OPAQUE_WHITE:
        desc.BorderColor[0] = desc.BorderColor[1] = desc.BorderColor[2] = desc.BorderColor[3] = 1.0f;
        break;
    default:
        desc.BorderColor[3] = 1.0f;
        break;
    }
    desc.MinLOD = src.minLOD;
    desc.MaxLOD = src.maxLOD;
    const HRESULT hr = context->device->CreateSamplerState(&desc, &state);
    if (FAILED(hr)) {
        error = "ID3D11Device::CreateSamplerState failed.";
        return;
    }
    valid = true;
}

D3D11DescriptorSet::D3D11DescriptorSet(D3D11DeviceContext *deviceContext, const RenderDescriptorSetDesc &desc)
    : context(deviceContext) {
    if (!context || !context->isValid()) { error = "Invalid D3D11 device for descriptor set."; return; }
    if ((desc.descriptorRangesCount && !desc.descriptorRanges) ||
        (desc.lastRangeIsBoundless &&
         (!desc.descriptorRangesCount || !desc.boundlessRangeSize))) {
        error = "Invalid D3D11 descriptor-set range array or boundless range size.";
        return;
    }
    boundless = desc.lastRangeIsBoundless;
    boundlessRangeSize = desc.lastRangeIsBoundless ? desc.boundlessRangeSize : 0;
    for (uint32_t i = 0; i < desc.descriptorRangesCount; ++i) {
        const auto &range = desc.descriptorRanges[i];
        const bool isBoundlessRange = desc.lastRangeIsBoundless &&
            i == desc.descriptorRangesCount - 1;
        const uint32_t effectiveCount = isBoundlessRange
            ? desc.boundlessRangeSize : range.count;
        if ((isBoundlessRange &&
             range.type != RenderDescriptorRangeType::TEXTURE &&
             range.type != RenderDescriptorRangeType::SAMPLER) ||
            !effectiveCount || range.immutableSampler ||
            range.binding > UINT_MAX - (isBoundlessRange ? 16u : effectiveCount) ||
            range.type == RenderDescriptorRangeType::UNKNOWN ||
            range.type == RenderDescriptorRangeType::STRUCTURED_BUFFER ||
            range.type == RenderDescriptorRangeType::READ_WRITE_STRUCTURED_BUFFER ||
            range.type == RenderDescriptorRangeType::FORMATTED_BUFFER ||
            range.type == RenderDescriptorRangeType::READ_WRITE_FORMATTED_BUFFER ||
            range.type == RenderDescriptorRangeType::READ_WRITE_BYTE_ADDRESS_BUFFER ||
            range.type == RenderDescriptorRangeType::READ_WRITE_TEXTURE ||
            range.type == RenderDescriptorRangeType::ACCELERATION_STRUCTURE) {
            error = "Descriptor range type is not supported by D3D11.";
            return;
        }
        ranges.push_back(range);
        for (uint32_t j = 0; j < effectiveCount; ++j) {
            Entry entry;
            entry.type = range.type;
            entry.slot = range.binding + (isBoundlessRange ? (j % 16u) : j);
            if (range.type == RenderDescriptorRangeType::CONSTANT_BUFFER &&
                entry.slot >= D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT) {
                error = "Constant-buffer register exceeds D3D11 slot limits.";
                return;
            }
            if (!isBoundlessRange &&
                (range.type == RenderDescriptorRangeType::TEXTURE ||
                 range.type == RenderDescriptorRangeType::BYTE_ADDRESS_BUFFER) &&
                entry.slot >= D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT) {
                error = "Shader-resource register exceeds D3D11 slot limits.";
                return;
            }
            if (!isBoundlessRange && range.type == RenderDescriptorRangeType::SAMPLER &&
                entry.slot >= D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT) {
                error = "Sampler register exceeds D3D11 slot limits.";
                return;
            }
            entries.push_back(std::move(entry));
        }
    }
    valid = true;
}

void D3D11DescriptorSet::setBuffer(uint32_t index, const RenderBuffer *buffer,
    uint64_t bufferSize, const RenderBufferStructuredView *structuredView,
    const RenderBufferFormattedView *formattedView) {
    if (!valid || index >= entries.size() || !buffer || structuredView || formattedView) {
        error = "Invalid D3D11 descriptor buffer assignment.";
        return;
    }
    auto *native = dynamic_cast<const D3D11Buffer *>(buffer);
    if (!native || !native->valid || native->context != context) {
        error = "Descriptor buffer belongs to another device/backend or is invalid.";
        return;
    }
    Entry &entry = entries[index];
    if (entry.type == RenderDescriptorRangeType::CONSTANT_BUFFER) {
        if (!(native->desc.flags & RenderBufferFlag::CONSTANT)) {
            error = "CONSTANT_BUFFER descriptor requires a constant buffer resource.";
            return;
        }
        const uint64_t size = bufferSize ? bufferSize : native->desc.size;
        if (!size || size > native->desc.size || size > 65536 || (size & 15)) {
            error = "Constant-buffer descriptor size is invalid for D3D11.";
            return;
        }
        if (native->constantPages.empty() || size > 65536) {
            error = "D3D11 constant-buffer descriptors require a dedicated constant page no larger than 64 KiB.";
            return;
        }
        UINT firstConstant = 0, numConstants = 0;
        uint32_t pageIndex = 0;
        ID3D11Buffer *constantPage = const_cast<D3D11Buffer *>(native)->getConstantPage(
            0, firstConstant, numConstants, pageIndex);
        if (!constantPage) {
            error = "Creating the D3D11 constant-buffer page failed.";
            return;
        }
        entry.constantBuffer = constantPage;
        entry.sourceBuffer = native;
        entry.numConstants = static_cast<UINT>(size / 16);
        entry.fullBufferRange = size == native->desc.size;
        entry.assigned = true;
        error.clear();
        return;
    }
    if (entry.type == RenderDescriptorRangeType::BYTE_ADDRESS_BUFFER) {
        const uint64_t size = bufferSize ? bufferSize : native->desc.size;
        if (!(native->desc.flags & RenderBufferFlag::STORAGE) ||
            !size || size > native->desc.size || (size & 3) || size / 4 > UINT_MAX) {
            error = "BYTE_ADDRESS_BUFFER descriptor requires a raw storage buffer and valid size.";
            return;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC view = {};
        view.Format = DXGI_FORMAT_R32_TYPELESS;
        view.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        view.BufferEx.FirstElement = 0;
        view.BufferEx.NumElements = static_cast<UINT>(size / 4);
        view.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        const HRESULT hr = native->context->device->CreateShaderResourceView(
            native->resource.Get(), &view, &entry.shaderResource);
        if (FAILED(hr)) error = "CreateShaderResourceView failed for raw buffer.";
        else { entry.assigned = true; error.clear(); }
        return;
    }
    error = "setBuffer used with a descriptor range that is not a buffer type.";
}

void D3D11DescriptorSet::setTexture(uint32_t index, const RenderTexture *texture,
    RenderTextureLayout, const RenderTextureView *textureView) {
    if (!valid || index >= entries.size() || !texture ||
        entries[index].type != RenderDescriptorRangeType::TEXTURE) {
        error = "Invalid D3D11 texture descriptor assignment.";
        return;
    }
    auto *native = dynamic_cast<const D3D11Texture *>(texture);
    if (!native || !native->valid || native->context != context) {
        error = "Descriptor texture belongs to another device/backend or is invalid.";
        return;
    }
    if (textureView) {
        auto *view = dynamic_cast<const D3D11TextureView *>(textureView);
        if (!view || !view->valid || !view->srv || view->texture != native) {
            error = "Texture descriptor requires a valid D3D11 SRV view.";
            return;
        }
        entries[index].shaderResource = view->srv;
        entries[index].assigned = true;
        error.clear();
    } else {
        RenderTextureViewDesc viewDesc;
        viewDesc.format = native->desc.format;
        viewDesc.dimension = RenderTextureDimensionToView(native->desc.dimension);
        auto view = native->createTextureView(viewDesc);
        auto *nativeView = dynamic_cast<D3D11TextureView *>(view.get());
        if (!nativeView || !nativeView->valid || !nativeView->srv) {
            error = "Failed to create a default D3D11 SRV for texture descriptor.";
            return;
        }
        entries[index].shaderResource = nativeView->srv;
        entries[index].assigned = true;
        error.clear();
    }
}

void D3D11DescriptorSet::setSampler(uint32_t index, const RenderSampler *sampler) {
    if (!valid || index >= entries.size() ||
        entries[index].type != RenderDescriptorRangeType::SAMPLER || !sampler) {
        error = "Invalid D3D11 sampler descriptor assignment.";
        return;
    }
    auto *native = dynamic_cast<const D3D11Sampler *>(sampler);
    if (!native || !native->valid || native->context != context) {
        error = "Descriptor sampler belongs to another device/backend or is invalid.";
        return;
    }
    entries[index].sampler = native->state;
    entries[index].assigned = true;
    error.clear();
}

void D3D11DescriptorSet::setAccelerationStructure(uint32_t,
    const RenderAccelerationStructure *) {
    error = "D3D11 does not support acceleration-structure descriptors.";
}

D3D11Shader::D3D11Shader(const void *data, uint64_t size,
                         const char *entryPoint, RenderShaderFormat shaderFormat)
    : entryPointName(entryPoint ? entryPoint : "") {
    if (!data || !size || size > std::numeric_limits<size_t>::max() ||
        shaderFormat != RenderShaderFormat::DXBC) {
        error = "D3D11 shader requires non-empty DXBC bytecode.";
        return;
    }
    const auto *bytes = static_cast<const uint8_t *>(data);
    if (size < 4 || std::memcmp(bytes, "DXBC", 4) != 0) {
        error = "Shader bytecode does not have the DXBC container signature.";
        return;
    }
    bytecode.assign(bytes, bytes + static_cast<size_t>(size));
    valid = true;
}

void D3D11Shader::setName(const std::string &) {
    // D3D11 shader objects are created from this bytecode by the pipeline,
    // which owns the native stage objects and their debug names.
}

} // namespace plume
