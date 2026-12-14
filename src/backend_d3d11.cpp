#include "runtime_internal.h"

#include <algorithm>
#include <array>

namespace oxr_null {

namespace {

constexpr std::array<int64_t, 9> kD3D11Formats = {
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

class D3D11Backend final : public IGraphicsBackend {
public:
  explicit D3D11Backend(ID3D11Device* device) : device_(device) {
    device_->AddRef();
  }

  ~D3D11Backend() override {
    if (device_) {
      device_->Release();
      device_ = nullptr;
    }
  }

  const char* name() const override { return "D3D11"; }

  void enumerateFormats(std::vector<int64_t>& out) const override {
    out.assign(kD3D11Formats.begin(), kD3D11Formats.end());
  }

  bool formatSupported(int64_t format) const override {
    return std::find(kD3D11Formats.begin(), kD3D11Formats.end(), format) != kD3D11Formats.end();
  }

  XrResult createSwapchainImages(
      const XrSwapchainCreateInfo& info,
      uint32_t imageCount,
      std::vector<void*>& outHandles) override {
    const DXGI_FORMAT fmt = static_cast<DXGI_FORMAT>(info.format);
    const bool depth = isDepthFormat(fmt);

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = info.width;
    desc.Height = info.height;
    desc.MipLevels = std::max(info.mipCount, 1u);
    desc.ArraySize = std::max(info.arraySize, 1u);
    desc.Format = fmt;
    desc.SampleDesc.Count = std::max(info.sampleCount, 1u);
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = 0;
    desc.MiscFlags = 0;

    if (depth) {
      desc.BindFlags |= D3D11_BIND_DEPTH_STENCIL;
    } else {
      if ((info.usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) || info.usageFlags == 0) {
        desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
      }
      if (info.usageFlags & XR_SWAPCHAIN_USAGE_SAMPLED_BIT) {
        desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
      }
      if ((info.usageFlags & XR_SWAPCHAIN_USAGE_UNORDERED_ACCESS_BIT) && !isSrgbFormat(fmt)) {
        desc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
      }
    }

    outHandles.reserve(imageCount);
    for (uint32_t i = 0; i < imageCount; ++i) {
      ID3D11Texture2D* texture = nullptr;
      HRESULT hr = device_->CreateTexture2D(&desc, nullptr, &texture);
      if (FAILED(hr) || !texture) {
        for (void* h : outHandles) {
          destroySwapchainImage(h);
        }
        outHandles.clear();
        logLine("D3D11 CreateTexture2D failed hr=0x%08lX (%ux%u fmt=%lld array=%u)",
            static_cast<unsigned long>(hr), info.width, info.height,
            static_cast<long long>(info.format), info.arraySize);
        return XR_ERROR_RUNTIME_FAILURE;
      }
      outHandles.push_back(texture);
    }
    return XR_SUCCESS;
  }

  XrResult writeSwapchainImages(
      const std::vector<void*>& handles,
      uint32_t count,
      XrSwapchainImageBaseHeader* out) const override {
    auto* images = reinterpret_cast<XrSwapchainImageD3D11KHR*>(out);
    for (uint32_t i = 0; i < count; ++i) {
      if (images[i].type != XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR) {
        return XR_ERROR_VALIDATION_FAILURE;
      }
      images[i].texture = static_cast<ID3D11Texture2D*>(handles[i]);
    }
    return XR_SUCCESS;
  }

  void destroySwapchainImage(void* handle) override {
    if (handle) {
      static_cast<ID3D11Texture2D*>(handle)->Release();
    }
  }

private:
  ID3D11Device* device_ = nullptr;
};

}  // namespace

std::unique_ptr<IGraphicsBackend> createD3D11Backend(
    const XrGraphicsBindingD3D11KHR& binding, XrResult& outError) {
  if (!binding.device) {
    outError = XR_ERROR_GRAPHICS_DEVICE_INVALID;
    return nullptr;
  }
  outError = XR_SUCCESS;
  return std::make_unique<D3D11Backend>(binding.device);
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetD3D11GraphicsRequirementsKHR(
    XrInstance, XrSystemId systemId,
    XrGraphicsRequirementsD3D11KHR* graphicsRequirements) {
  if (systemId != kSystemId || !graphicsRequirements ||
      graphicsRequirements->type != XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR) {
    return XR_ERROR_VALIDATION_FAILURE;
  }

  LUID luid{};
  std::string adapterName;
  if (!selectDxgiAdapterLuid(luid, adapterName)) {
    return XR_ERROR_RUNTIME_FAILURE;
  }

  graphicsRequirements->adapterLuid = luid;
  graphicsRequirements->minFeatureLevel = D3D_FEATURE_LEVEL_11_0;
  logLine("D3D11 graphics adapter: %s (LUID %08lX:%08lX)",
      adapterName.c_str(),
      static_cast<unsigned long>(luid.HighPart),
      static_cast<unsigned long>(luid.LowPart));
  return XR_SUCCESS;
}

}  // namespace oxr_null
