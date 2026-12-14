#include "runtime_internal.h"

#include <algorithm>
#include <array>

namespace oxr_null {

namespace {

constexpr std::array<int64_t, 8> kVulkanFormats = {
  VK_FORMAT_R8G8B8A8_SRGB,
  VK_FORMAT_B8G8R8A8_SRGB,
  VK_FORMAT_R8G8B8A8_UNORM,
  VK_FORMAT_B8G8R8A8_UNORM,
  VK_FORMAT_R16G16B16A16_SFLOAT,
  VK_FORMAT_D32_SFLOAT,
  VK_FORMAT_D24_UNORM_S8_UINT,
  VK_FORMAT_D16_UNORM,
};

bool isDepthFormat(VkFormat fmt) {
  return fmt == VK_FORMAT_D32_SFLOAT ||
         fmt == VK_FORMAT_D24_UNORM_S8_UINT ||
         fmt == VK_FORMAT_D16_UNORM;
}

PFN_vkGetInstanceProcAddr vulkanLoader() {
  static HMODULE library = LoadLibraryW(L"vulkan-1.dll");
  return library
      ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(
            GetProcAddress(library, "vkGetInstanceProcAddr"))
      : nullptr;
}

struct VulkanImageHandle {
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
};

struct VulkanFunctions {
  PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  PFN_vkGetPhysicalDeviceMemoryProperties memoryProperties = nullptr;
  PFN_vkCreateImage createImage = nullptr;
  PFN_vkDestroyImage destroyImage = nullptr;
  PFN_vkGetImageMemoryRequirements imageRequirements = nullptr;
  PFN_vkAllocateMemory allocateMemory = nullptr;
  PFN_vkFreeMemory freeMemory = nullptr;
  PFN_vkBindImageMemory bindImageMemory = nullptr;
  VkPhysicalDeviceMemoryProperties memory{};
};

bool loadVulkanFunctions(VulkanFunctions& vk, const XrGraphicsBindingVulkanKHR& binding) {
  vk.getInstanceProcAddr = vulkanLoader();
  if (!vk.getInstanceProcAddr)
    return false;

  vk.instance = binding.instance;
  vk.physical = binding.physicalDevice;
  vk.device = binding.device;

  auto gipa = vk.getInstanceProcAddr;
  vk.memoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
      gipa(vk.instance, "vkGetPhysicalDeviceMemoryProperties"));
  auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
      gipa(vk.instance, "vkGetDeviceProcAddr"));
  if (!vk.memoryProperties || !gdpa)
    return false;

  vk.createImage = reinterpret_cast<PFN_vkCreateImage>(gdpa(vk.device, "vkCreateImage"));
  vk.destroyImage = reinterpret_cast<PFN_vkDestroyImage>(gdpa(vk.device, "vkDestroyImage"));
  vk.imageRequirements = reinterpret_cast<PFN_vkGetImageMemoryRequirements>(
      gdpa(vk.device, "vkGetImageMemoryRequirements"));
  vk.allocateMemory = reinterpret_cast<PFN_vkAllocateMemory>(gdpa(vk.device, "vkAllocateMemory"));
  vk.freeMemory = reinterpret_cast<PFN_vkFreeMemory>(gdpa(vk.device, "vkFreeMemory"));
  vk.bindImageMemory = reinterpret_cast<PFN_vkBindImageMemory>(
      gdpa(vk.device, "vkBindImageMemory"));

  if (!vk.createImage || !vk.destroyImage || !vk.imageRequirements ||
      !vk.allocateMemory || !vk.freeMemory || !vk.bindImageMemory) {
    return false;
  }

  vk.memoryProperties(vk.physical, &vk.memory);
  return true;
}

class VulkanBackend final : public IGraphicsBackend {
public:
  explicit VulkanBackend(VulkanFunctions vk) : vk_(vk) {}

  const char* name() const override { return "Vulkan"; }

  void enumerateFormats(std::vector<int64_t>& out) const override {
    out.assign(kVulkanFormats.begin(), kVulkanFormats.end());
  }

  bool formatSupported(int64_t format) const override {
    return std::find(kVulkanFormats.begin(), kVulkanFormats.end(), format) != kVulkanFormats.end();
  }

  XrResult createSwapchainImages(
      const XrSwapchainCreateInfo& info,
      uint32_t imageCount,
      std::vector<void*>& outHandles) override {
    const VkFormat fmt = static_cast<VkFormat>(info.format);
    const bool depth = isDepthFormat(fmt);

    VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (depth || (info.usageFlags & XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
      usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    } else if ((info.usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) || info.usageFlags == 0) {
      usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    if (info.usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (info.usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT) usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (info.usageFlags & XR_SWAPCHAIN_USAGE_SAMPLED_BIT) usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (info.usageFlags & XR_SWAPCHAIN_USAGE_UNORDERED_ACCESS_BIT) usage |= VK_IMAGE_USAGE_STORAGE_BIT;

    outHandles.reserve(imageCount);
    for (uint32_t n = 0; n < imageCount; ++n) {
      VkImageCreateInfo imageInfo{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
      imageInfo.flags = depth ? 0u : VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
      imageInfo.imageType = VK_IMAGE_TYPE_2D;
      imageInfo.format = fmt;
      imageInfo.extent = { info.width, info.height, 1 };
      imageInfo.mipLevels = std::max(info.mipCount, 1u);
      imageInfo.arrayLayers = std::max(info.arraySize, 1u);
      imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
      imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
      imageInfo.usage = usage;
      imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
      imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

      auto* entry = new VulkanImageHandle();
      if (vk_.createImage(vk_.device, &imageInfo, nullptr, &entry->image) != VK_SUCCESS) {
        delete entry;
        for (void* h : outHandles) destroySwapchainImage(h);
        outHandles.clear();
        return XR_ERROR_RUNTIME_FAILURE;
      }

      VkMemoryRequirements need{};
      vk_.imageRequirements(vk_.device, entry->image, &need);

      uint32_t type = UINT32_MAX;
      for (uint32_t t = 0; t < vk_.memory.memoryTypeCount && type == UINT32_MAX; ++t) {
        if ((need.memoryTypeBits & (1u << t)) &&
            (vk_.memory.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
          type = t;
        }
      }
      for (uint32_t t = 0; t < vk_.memory.memoryTypeCount && type == UINT32_MAX; ++t) {
        if (need.memoryTypeBits & (1u << t)) {
          type = t;
        }
      }

      VkMemoryAllocateInfo allocInfo{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
      allocInfo.allocationSize = need.size;
      allocInfo.memoryTypeIndex = type;

      if (type == UINT32_MAX ||
          vk_.allocateMemory(vk_.device, &allocInfo, nullptr, &entry->memory) != VK_SUCCESS ||
          vk_.bindImageMemory(vk_.device, entry->image, entry->memory, 0) != VK_SUCCESS) {
        destroySwapchainImage(entry);
        for (void* h : outHandles) destroySwapchainImage(h);
        outHandles.clear();
        return XR_ERROR_RUNTIME_FAILURE;
      }

      outHandles.push_back(entry);
    }
    return XR_SUCCESS;
  }

  XrResult writeSwapchainImages(
      const std::vector<void*>& handles,
      uint32_t count,
      XrSwapchainImageBaseHeader* out) const override {
    auto* images = reinterpret_cast<XrSwapchainImageVulkanKHR*>(out);
    for (uint32_t i = 0; i < count; ++i) {
      if (images[i].type != XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR) {
        return XR_ERROR_VALIDATION_FAILURE;
      }
      images[i].image = static_cast<VulkanImageHandle*>(handles[i])->image;
    }
    return XR_SUCCESS;
  }

  void destroySwapchainImage(void* handle) override {
    auto* entry = static_cast<VulkanImageHandle*>(handle);
    if (!entry) return;
    if (entry->image) vk_.destroyImage(vk_.device, entry->image, nullptr);
    if (entry->memory) vk_.freeMemory(vk_.device, entry->memory, nullptr);
    delete entry;
  }

private:
  VulkanFunctions vk_{};
};

}  // namespace

std::unique_ptr<IGraphicsBackend> createVulkanBackend(
    const XrGraphicsBindingVulkanKHR& binding, XrResult& outError) {
  if (!binding.instance || !binding.physicalDevice || !binding.device) {
    outError = XR_ERROR_GRAPHICS_DEVICE_INVALID;
    return nullptr;
  }
  VulkanFunctions vk{};
  if (!loadVulkanFunctions(vk, binding)) {
    outError = XR_ERROR_RUNTIME_FAILURE;
    return nullptr;
  }
  outError = XR_SUCCESS;
  return std::make_unique<VulkanBackend>(vk);
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetVulkanGraphicsRequirementsKHR(
    XrInstance, XrSystemId systemId,
    XrGraphicsRequirementsVulkanKHR* requirements) {
  if (systemId != kSystemId || !requirements ||
      requirements->type != XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR) {
    return XR_ERROR_VALIDATION_FAILURE;
  }
  requirements->minApiVersionSupported = XR_MAKE_VERSION(1, 0, 0);
  requirements->maxApiVersionSupported = XR_MAKE_VERSION(1, 4, 0);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetVulkanInstanceExtensionsKHR(
    XrInstance, XrSystemId, uint32_t capacity, uint32_t* count, char* buffer) {
  return copyString(capacity, count, buffer, std::string());
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetVulkanDeviceExtensionsKHR(
    XrInstance, XrSystemId, uint32_t capacity, uint32_t* count, char* buffer) {
  return copyString(capacity, count, buffer, std::string());
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetVulkanGraphicsDeviceKHR(
    XrInstance, XrSystemId systemId, VkInstance vkInstance, VkPhysicalDevice* physical) {
  if (systemId != kSystemId || !vkInstance || !physical) {
    return XR_ERROR_VALIDATION_FAILURE;
  }
  PFN_vkGetInstanceProcAddr gipa = vulkanLoader();
  if (!gipa) return XR_ERROR_RUNTIME_FAILURE;

  auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
      gipa(vkInstance, "vkEnumeratePhysicalDevices"));
  auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
      gipa(vkInstance, "vkGetPhysicalDeviceProperties"));
  if (!enumerate || !properties) return XR_ERROR_RUNTIME_FAILURE;

  uint32_t n = 0;
  if (enumerate(vkInstance, &n, nullptr) != VK_SUCCESS || !n) {
    return XR_ERROR_RUNTIME_FAILURE;
  }

  std::vector<VkPhysicalDevice> devices(n);
  enumerate(vkInstance, &n, devices.data());
  devices.resize(n);

  VkPhysicalDevice chosen = devices[0];
  for (VkPhysicalDevice d : devices) {
    VkPhysicalDeviceProperties p{};
    properties(d, &p);
    if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
      chosen = d;
      break;
    }
  }

  VkPhysicalDeviceProperties p{};
  properties(chosen, &p);
  logLine("Vulkan graphics device: %s", p.deviceName);
  *physical = chosen;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateVulkanInstanceKHR(
    XrInstance, const XrVulkanInstanceCreateInfoKHR* createInfo,
    VkInstance* vulkanInstance, VkResult* vulkanResult) {
  if (!createInfo || createInfo->systemId != kSystemId ||
      !createInfo->vulkanCreateInfo || !vulkanInstance || !vulkanResult) {
    return XR_ERROR_VALIDATION_FAILURE;
  }
  PFN_vkGetInstanceProcAddr gipa = createInfo->pfnGetInstanceProcAddr
      ? createInfo->pfnGetInstanceProcAddr
      : vulkanLoader();
  if (!gipa)
    return XR_ERROR_RUNTIME_FAILURE;

  auto createInst = reinterpret_cast<PFN_vkCreateInstance>(
      gipa(VK_NULL_HANDLE, "vkCreateInstance"));
  if (!createInst)
    return XR_ERROR_RUNTIME_FAILURE;

  *vulkanResult = createInst(createInfo->vulkanCreateInfo, createInfo->vulkanAllocator, vulkanInstance);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateVulkanDeviceKHR(
    XrInstance, const XrVulkanDeviceCreateInfoKHR* createInfo,
    VkDevice* vulkanDevice, VkResult* vulkanResult) {
  if (!createInfo || createInfo->systemId != kSystemId ||
      !createInfo->vulkanPhysicalDevice || !createInfo->vulkanCreateInfo ||
      !vulkanDevice || !vulkanResult) {
    return XR_ERROR_VALIDATION_FAILURE;
  }
  PFN_vkGetInstanceProcAddr gipa = createInfo->pfnGetInstanceProcAddr
      ? createInfo->pfnGetInstanceProcAddr
      : vulkanLoader();
  if (!gipa)
    return XR_ERROR_RUNTIME_FAILURE;

  auto createDev = reinterpret_cast<PFN_vkCreateDevice>(
      gipa(VK_NULL_HANDLE, "vkCreateDevice"));
  if (!createDev)
    return XR_ERROR_RUNTIME_FAILURE;

  *vulkanResult = createDev(createInfo->vulkanPhysicalDevice, createInfo->vulkanCreateInfo,
      createInfo->vulkanAllocator, vulkanDevice);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetVulkanGraphicsDevice2KHR(
    XrInstance instance, const XrVulkanGraphicsDeviceGetInfoKHR* getInfo,
    VkPhysicalDevice* vulkanPhysicalDevice) {
  if (!getInfo || !vulkanPhysicalDevice)
    return XR_ERROR_VALIDATION_FAILURE;
  return xrGetVulkanGraphicsDeviceKHR(instance, getInfo->systemId,
      getInfo->vulkanInstance, vulkanPhysicalDevice);
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetVulkanGraphicsRequirements2KHR(
    XrInstance instance, XrSystemId systemId,
    XrGraphicsRequirementsVulkan2KHR* graphicsRequirements) {
  return xrGetVulkanGraphicsRequirementsKHR(instance, systemId, graphicsRequirements);
}

}  // namespace oxr_null
