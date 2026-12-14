#include "runtime_internal.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace oxr_null {

namespace {

constexpr std::array<int64_t, 9> kD3D12Formats = {
  DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
  DXGI_FORMAT_B8G8R8A8_UNORM_SRGB,
  DXGI_FORMAT_R8G8B8A8_UNORM,
  DXGI_FORMAT_B8G8R8A8_UNORM,
  DXGI_FORMAT_R16G16B16A16_FLOAT,
  DXGI_FORMAT_R10G10B10A2_UNORM,
  DXGI_FORMAT_D32_FLOAT,
  DXGI_FORMAT_D24_UNORM_S8_UINT,
  DXGI_FORMAT_D16_UNORM,
};

bool isDepthFormat(DXGI_FORMAT fmt) {
  return fmt == DXGI_FORMAT_D32_FLOAT ||
         fmt == DXGI_FORMAT_D24_UNORM_S8_UINT ||
         fmt == DXGI_FORMAT_D16_UNORM;
}

bool isSrgbFormat(DXGI_FORMAT fmt) {
  return fmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
         fmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
}

bool isBgra8Format(DXGI_FORMAT fmt) {
  return fmt == DXGI_FORMAT_B8G8R8A8_UNORM ||
         fmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
}

bool isRgbaOrBgra8Format(DXGI_FORMAT fmt) {
  return fmt == DXGI_FORMAT_R8G8B8A8_UNORM ||
         fmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
         isBgra8Format(fmt);
}

class D3D12Backend final : public IGraphicsBackend {
public:
  D3D12Backend(ID3D12Device* device, ID3D12CommandQueue* queue)
      : device_(device), queue_(queue) {
    device_->AddRef();
    queue_->AddRef();
  }

  ~D3D12Backend() override {
    if (fenceEvent_) CloseHandle(fenceEvent_);
    if (fence_) fence_->Release();
    if (cmdList_) cmdList_->Release();
    if (cmdAlloc_) cmdAlloc_->Release();
    if (queue_) queue_->Release();
    if (device_) device_->Release();
  }

  const char* name() const override { return "D3D12"; }

  void enumerateFormats(std::vector<int64_t>& out) const override {
    out.assign(kD3D12Formats.begin(), kD3D12Formats.end());
  }

  bool formatSupported(int64_t format) const override {
    return std::find(kD3D12Formats.begin(), kD3D12Formats.end(), format) != kD3D12Formats.end();
  }

  XrResult createSwapchainImages(
      const XrSwapchainCreateInfo& info,
      uint32_t imageCount,
      std::vector<void*>& outHandles) override {
    const DXGI_FORMAT fmt = static_cast<DXGI_FORMAT>(info.format);
    const bool depth = isDepthFormat(fmt);

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Alignment = 0;
    desc.Width = info.width;
    desc.Height = info.height;
    desc.DepthOrArraySize = static_cast<UINT16>(std::max(info.arraySize, 1u));
    desc.MipLevels = static_cast<UINT16>(std::max(info.mipCount, 1u));
    desc.Format = fmt;
    desc.SampleDesc.Count = std::max(info.sampleCount, 1u);
    desc.SampleDesc.Quality = 0;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;

    D3D12_RESOURCE_STATES initialState = D3D12_RESOURCE_STATE_COMMON;
    if (depth) {
      desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
      initialState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    } else {
      if ((info.usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) || info.usageFlags == 0) {
        desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        initialState = D3D12_RESOURCE_STATE_RENDER_TARGET;
      }
      if ((info.usageFlags & XR_SWAPCHAIN_USAGE_UNORDERED_ACCESS_BIT) && !isSrgbFormat(fmt)) {
        desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
      }
    }

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    heap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

    outHandles.reserve(imageCount);
    for (uint32_t i = 0; i < imageCount; ++i) {
      ID3D12Resource* resource = nullptr;
      HRESULT hr = device_->CreateCommittedResource(
          &heap, D3D12_HEAP_FLAG_NONE, &desc, initialState, nullptr,
          __uuidof(ID3D12Resource), reinterpret_cast<void**>(&resource));
      if (FAILED(hr) || !resource) {
        for (void* h : outHandles) destroySwapchainImage(h);
        outHandles.clear();
        logLine("D3D12 CreateCommittedResource failed hr=0x%08lX (%ux%u fmt=%lld array=%u)",
            static_cast<unsigned long>(hr), info.width, info.height,
            static_cast<long long>(info.format), info.arraySize);
        return XR_ERROR_RUNTIME_FAILURE;
      }
      outHandles.push_back(resource);
    }
    return XR_SUCCESS;
  }

  XrResult writeSwapchainImages(
      const std::vector<void*>& handles,
      uint32_t count,
      XrSwapchainImageBaseHeader* out) const override {
    auto* images = reinterpret_cast<XrSwapchainImageD3D12KHR*>(out);
    for (uint32_t i = 0; i < count; ++i) {
      if (images[i].type != XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR) {
        return XR_ERROR_VALIDATION_FAILURE;
      }
      images[i].texture = static_cast<ID3D12Resource*>(handles[i]);
    }
    return XR_SUCCESS;
  }

  void destroySwapchainImage(void* handle) override {
    if (handle) {
      static_cast<ID3D12Resource*>(handle)->Release();
    }
  }

  bool readbackSwapchainImage(
      void* handle, uint32_t arrayIndex, uint32_t width, uint32_t height,
      int64_t format, ReadbackImage& out) override {
    auto* src = static_cast<ID3D12Resource*>(handle);
    const DXGI_FORMAT fmt = static_cast<DXGI_FORMAT>(format);
    if (!src || !isRgbaOrBgra8Format(fmt) || width == 0 || height == 0)
      return false;

    if (!ensureReadbackObjects())
      return false;

    D3D12_RESOURCE_DESC srcDesc = src->GetDesc();
    if (arrayIndex >= srcDesc.DepthOrArraySize)
      return false;

    const UINT subresource = arrayIndex * std::max<UINT>(srcDesc.MipLevels, 1u);
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT numRows = 0;
    UINT64 rowSizeInBytes = 0;
    UINT64 totalBytes = 0;
    device_->GetCopyableFootprints(&srcDesc, subresource, 1, 0,
        &footprint, &numRows, &rowSizeInBytes, &totalBytes);
    if (totalBytes == 0)
      return false;

    D3D12_HEAP_PROPERTIES rbHeap{};
    rbHeap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC rbDesc{};
    rbDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rbDesc.Width = totalBytes;
    rbDesc.Height = 1;
    rbDesc.DepthOrArraySize = 1;
    rbDesc.MipLevels = 1;
    rbDesc.Format = DXGI_FORMAT_UNKNOWN;
    rbDesc.SampleDesc.Count = 1;
    rbDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    ID3D12Resource* readbackBuf = nullptr;
    if (FAILED(device_->CreateCommittedResource(
            &rbHeap, D3D12_HEAP_FLAG_NONE, &rbDesc, D3D12_RESOURCE_STATE_COPY_DEST,
            nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&readbackBuf))) ||
        !readbackBuf) {
      return false;
    }

    if (FAILED(cmdAlloc_->Reset()) || FAILED(cmdList_->Reset(cmdAlloc_, nullptr))) {
      readbackBuf->Release();
      return false;
    }

    const D3D12_RESOURCE_STATES restState =
        (srcDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET)
            ? D3D12_RESOURCE_STATE_RENDER_TARGET
            : D3D12_RESOURCE_STATE_COMMON;

    D3D12_RESOURCE_BARRIER toCopy{};
    toCopy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    toCopy.Transition.pResource = src;
    toCopy.Transition.Subresource = subresource;
    toCopy.Transition.StateBefore = restState;
    toCopy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    cmdList_->ResourceBarrier(1, &toCopy);

    D3D12_TEXTURE_COPY_LOCATION dstLoc{};
    dstLoc.pResource = readbackBuf;
    dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dstLoc.PlacedFootprint = footprint;

    D3D12_TEXTURE_COPY_LOCATION srcLoc{};
    srcLoc.pResource = src;
    srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    srcLoc.SubresourceIndex = subresource;

    cmdList_->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);

    D3D12_RESOURCE_BARRIER toRest = toCopy;
    toRest.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    toRest.Transition.StateAfter = restState;
    cmdList_->ResourceBarrier(1, &toRest);

    if (FAILED(cmdList_->Close())) {
      readbackBuf->Release();
      return false;
    }

    ID3D12CommandList* lists[] = { cmdList_ };
    queue_->ExecuteCommandLists(1, lists);

    const uint64_t waitVal = ++fenceValue_;
    if (FAILED(queue_->Signal(fence_, waitVal))) {
      readbackBuf->Release();
      return false;
    }
    if (fence_->GetCompletedValue() < waitVal) {
      if (FAILED(fence_->SetEventOnCompletion(waitVal, fenceEvent_))) {
        readbackBuf->Release();
        return false;
      }
      WaitForSingleObject(fenceEvent_, 5000);
    }

    D3D12_RANGE readRange{ 0, static_cast<SIZE_T>(totalBytes) };
    void* mapped = nullptr;
    if (FAILED(readbackBuf->Map(0, &readRange, &mapped)) || !mapped) {
      readbackBuf->Release();
      return false;
    }

    out.width = width;
    out.height = height;
    out.rowPitch = width * 4;
    out.rgba.resize(static_cast<size_t>(out.rowPitch) * height);

    const bool swizzle = isBgra8Format(fmt);
    const auto* srcBytes = static_cast<const uint8_t*>(mapped) + footprint.Offset;
    const uint32_t srcPitch = footprint.Footprint.RowPitch;
    for (uint32_t y = 0; y < height; ++y) {
      const uint8_t* sRow = srcBytes + static_cast<size_t>(y) * srcPitch;
      uint8_t* dRow = out.rgba.data() + static_cast<size_t>(y) * out.rowPitch;
      if (!swizzle) {
        std::memcpy(dRow, sRow, out.rowPitch);
      } else {
        for (uint32_t x = 0; x < width; ++x) {
          dRow[x * 4 + 0] = sRow[x * 4 + 2];
          dRow[x * 4 + 1] = sRow[x * 4 + 1];
          dRow[x * 4 + 2] = sRow[x * 4 + 0];
          dRow[x * 4 + 3] = sRow[x * 4 + 3];
        }
      }
    }

    D3D12_RANGE writtenRange{ 0, 0 };
    readbackBuf->Unmap(0, &writtenRange);
    readbackBuf->Release();
    return true;
  }

private:
  bool ensureReadbackObjects() {
    if (cmdAlloc_ && cmdList_ && fence_ && fenceEvent_)
      return true;
    if (!cmdAlloc_ && FAILED(device_->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator),
            reinterpret_cast<void**>(&cmdAlloc_)))) {
      return false;
    }
    if (!cmdList_) {
      if (FAILED(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
              cmdAlloc_, nullptr, __uuidof(ID3D12GraphicsCommandList),
              reinterpret_cast<void**>(&cmdList_)))) {
        return false;
      }
      cmdList_->Close();
    }
    if (!fence_ && FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE,
            __uuidof(ID3D12Fence), reinterpret_cast<void**>(&fence_)))) {
      return false;
    }
    if (!fenceEvent_) {
      fenceEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
      if (!fenceEvent_) return false;
    }
    return true;
  }

  ID3D12Device* device_ = nullptr;
  ID3D12CommandQueue* queue_ = nullptr;
  ID3D12CommandAllocator* cmdAlloc_ = nullptr;
  ID3D12GraphicsCommandList* cmdList_ = nullptr;
  ID3D12Fence* fence_ = nullptr;
  HANDLE fenceEvent_ = nullptr;
  uint64_t fenceValue_ = 0;
};

}  // namespace

std::unique_ptr<IGraphicsBackend> createD3D12Backend(
    const XrGraphicsBindingD3D12KHR& binding, XrResult& outError) {
  if (!binding.device || !binding.queue) {
    outError = XR_ERROR_GRAPHICS_DEVICE_INVALID;
    return nullptr;
  }
  outError = XR_SUCCESS;
  return std::make_unique<D3D12Backend>(binding.device, binding.queue);
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetD3D12GraphicsRequirementsKHR(
    XrInstance, XrSystemId systemId,
    XrGraphicsRequirementsD3D12KHR* graphicsRequirements) {
  if (systemId != kSystemId || !graphicsRequirements ||
      graphicsRequirements->type != XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR) {
    return XR_ERROR_VALIDATION_FAILURE;
  }

  LUID luid{};
  std::string adapterName;
  if (!selectDxgiAdapterLuid(luid, adapterName)) {
    return XR_ERROR_RUNTIME_FAILURE;
  }

  graphicsRequirements->adapterLuid = luid;
  graphicsRequirements->minFeatureLevel = D3D_FEATURE_LEVEL_11_0;
  logLine("D3D12 graphics adapter: %s (LUID %08lX:%08lX)",
      adapterName.c_str(),
      static_cast<unsigned long>(luid.HighPart),
      static_cast<unsigned long>(luid.LowPart));
  return XR_SUCCESS;
}

}  // namespace oxr_null
