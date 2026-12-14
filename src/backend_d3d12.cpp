#include "runtime_internal.h"

#include <algorithm>
#include <array>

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

class D3D12Backend final : public IGraphicsBackend {
public:
  explicit D3D12Backend(ID3D12Device* device) : device_(device) {
    device_->AddRef();
  }

  ~D3D12Backend() override {
    if (device_) {
      device_->Release();
      device_ = nullptr;
    }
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
        for (void* h : outHandles) {
          destroySwapchainImage(h);
        }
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

private:
  ID3D12Device* device_ = nullptr;
};

}  // namespace

std::unique_ptr<IGraphicsBackend> createD3D12Backend(
    const XrGraphicsBindingD3D12KHR& binding, XrResult& outError) {
  if (!binding.device || !binding.queue) {
    outError = XR_ERROR_GRAPHICS_DEVICE_INVALID;
    return nullptr;
  }
  outError = XR_SUCCESS;
  return std::make_unique<D3D12Backend>(binding.device);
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
