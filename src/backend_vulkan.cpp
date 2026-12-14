#include "runtime_internal.h"

#include <algorithm>
#include <array>
#include <cstring>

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

bool isBgra8Format(VkFormat fmt) {
  return fmt == VK_FORMAT_B8G8R8A8_UNORM || fmt == VK_FORMAT_B8G8R8A8_SRGB;
}

bool isRgbaOrBgra8Format(VkFormat fmt) {
  return fmt == VK_FORMAT_R8G8B8A8_UNORM || fmt == VK_FORMAT_R8G8B8A8_SRGB ||
         isBgra8Format(fmt);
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
  PFN_vkGetDeviceProcAddr getDeviceProcAddr = nullptr;
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  uint32_t queueFamilyIndex = 0;
  uint32_t queueIndex = 0;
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
  vk.queueFamilyIndex = binding.queueFamilyIndex;
  vk.queueIndex = binding.queueIndex;

  auto gipa = vk.getInstanceProcAddr;
  vk.memoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
      gipa(vk.instance, "vkGetPhysicalDeviceMemoryProperties"));
  vk.getDeviceProcAddr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
      gipa(vk.instance, "vkGetDeviceProcAddr"));
  if (!vk.memoryProperties || !vk.getDeviceProcAddr)
    return false;

  auto gdpa = vk.getDeviceProcAddr;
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

      uint32_t type = findMemoryType(need.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true);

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

  bool readbackSwapchainImage(
      void* handle, uint32_t arrayIndex, uint32_t width, uint32_t height,
      int64_t format, ReadbackImage& out) override {
    auto* entry = static_cast<VulkanImageHandle*>(handle);
    const VkFormat fmt = static_cast<VkFormat>(format);
    if (!entry || !entry->image || !isRgbaOrBgra8Format(fmt) || width == 0 || height == 0)
      return false;

    auto gdpa = vk_.getDeviceProcAddr;
    auto pGetQueue = reinterpret_cast<PFN_vkGetDeviceQueue>(gdpa(vk_.device, "vkGetDeviceQueue"));
    auto pCreatePool = reinterpret_cast<PFN_vkCreateCommandPool>(gdpa(vk_.device, "vkCreateCommandPool"));
    auto pDestroyPool = reinterpret_cast<PFN_vkDestroyCommandPool>(gdpa(vk_.device, "vkDestroyCommandPool"));
    auto pAllocCmd = reinterpret_cast<PFN_vkAllocateCommandBuffers>(gdpa(vk_.device, "vkAllocateCommandBuffers"));
    auto pBeginCmd = reinterpret_cast<PFN_vkBeginCommandBuffer>(gdpa(vk_.device, "vkBeginCommandBuffer"));
    auto pEndCmd = reinterpret_cast<PFN_vkEndCommandBuffer>(gdpa(vk_.device, "vkEndCommandBuffer"));
    auto pBarrier = reinterpret_cast<PFN_vkCmdPipelineBarrier>(gdpa(vk_.device, "vkCmdPipelineBarrier"));
    auto pCopy = reinterpret_cast<PFN_vkCmdCopyImageToBuffer>(gdpa(vk_.device, "vkCmdCopyImageToBuffer"));
    auto pSubmit = reinterpret_cast<PFN_vkQueueSubmit>(gdpa(vk_.device, "vkQueueSubmit"));
    auto pWaitIdle = reinterpret_cast<PFN_vkQueueWaitIdle>(gdpa(vk_.device, "vkQueueWaitIdle"));
    auto pCreateBuf = reinterpret_cast<PFN_vkCreateBuffer>(gdpa(vk_.device, "vkCreateBuffer"));
    auto pDestroyBuf = reinterpret_cast<PFN_vkDestroyBuffer>(gdpa(vk_.device, "vkDestroyBuffer"));
    auto pBufReqs = reinterpret_cast<PFN_vkGetBufferMemoryRequirements>(gdpa(vk_.device, "vkGetBufferMemoryRequirements"));
    auto pBindBuf = reinterpret_cast<PFN_vkBindBufferMemory>(gdpa(vk_.device, "vkBindBufferMemory"));
    auto pMap = reinterpret_cast<PFN_vkMapMemory>(gdpa(vk_.device, "vkMapMemory"));
    auto pUnmap = reinterpret_cast<PFN_vkUnmapMemory>(gdpa(vk_.device, "vkUnmapMemory"));

    if (!pGetQueue || !pCreatePool || !pDestroyPool || !pAllocCmd || !pBeginCmd || !pEndCmd ||
        !pBarrier || !pCopy || !pSubmit || !pWaitIdle || !pCreateBuf || !pDestroyBuf ||
        !pBufReqs || !pBindBuf || !pMap || !pUnmap) {
      return false;
    }

    VkQueue queue = VK_NULL_HANDLE;
    pGetQueue(vk_.device, vk_.queueFamilyIndex, vk_.queueIndex, &queue);
    if (!queue) return false;

    const VkDeviceSize byteSize = static_cast<VkDeviceSize>(width) * height * 4;
    VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bci.size = byteSize;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    bool ok = false;

    do {
      if (pCreateBuf(vk_.device, &bci, nullptr, &buf) != VK_SUCCESS) break;
      VkMemoryRequirements req{};
      pBufReqs(vk_.device, buf, &req);
      uint32_t memType = findMemoryType(req.memoryTypeBits,
          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, false);
      if (memType == UINT32_MAX) break;

      VkMemoryAllocateInfo mai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
      mai.allocationSize = req.size;
      mai.memoryTypeIndex = memType;
      if (vk_.allocateMemory(vk_.device, &mai, nullptr, &mem) != VK_SUCCESS) break;
      if (pBindBuf(vk_.device, buf, mem, 0) != VK_SUCCESS) break;

      VkCommandPoolCreateInfo pci{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
      pci.queueFamilyIndex = vk_.queueFamilyIndex;
      pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
      if (pCreatePool(vk_.device, &pci, nullptr, &pool) != VK_SUCCESS) break;

      VkCommandBufferAllocateInfo cbai{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
      cbai.commandPool = pool;
      cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
      cbai.commandBufferCount = 1;
      VkCommandBuffer cmd = VK_NULL_HANDLE;
      if (pAllocCmd(vk_.device, &cbai, &cmd) != VK_SUCCESS) break;

      VkCommandBufferBeginInfo cbbi{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
      cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
      if (pBeginCmd(cmd, &cbbi) != VK_SUCCESS) break;

      VkImageMemoryBarrier toSrc{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
      toSrc.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
      toSrc.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      toSrc.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      toSrc.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      toSrc.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      toSrc.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      toSrc.image = entry->image;
      toSrc.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, arrayIndex, 1 };
      pBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
          0, 0, nullptr, 0, nullptr, 1, &toSrc);

      VkBufferImageCopy region{};
      region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, arrayIndex, 1 };
      region.imageExtent = { width, height, 1 };
      pCopy(cmd, entry->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &region);

      VkImageMemoryBarrier toColor = toSrc;
      toColor.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      toColor.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      toColor.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      toColor.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      pBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
          0, 0, nullptr, 0, nullptr, 1, &toColor);

      if (pEndCmd(cmd) != VK_SUCCESS) break;

      VkSubmitInfo si{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
      si.commandBufferCount = 1;
      si.pCommandBuffers = &cmd;
      if (pSubmit(queue, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS) break;
      if (pWaitIdle(queue) != VK_SUCCESS) break;

      void* mapped = nullptr;
      if (pMap(vk_.device, mem, 0, byteSize, 0, &mapped) != VK_SUCCESS || !mapped) break;

      out.width = width;
      out.height = height;
      out.rowPitch = width * 4;
      out.rgba.resize(static_cast<size_t>(byteSize));
      const bool swizzle = isBgra8Format(fmt);
      const auto* sBytes = static_cast<const uint8_t*>(mapped);
      if (!swizzle) {
        std::memcpy(out.rgba.data(), sBytes, static_cast<size_t>(byteSize));
      } else {
        for (size_t i = 0; i < static_cast<size_t>(width) * height; ++i) {
          out.rgba[i * 4 + 0] = sBytes[i * 4 + 2];
          out.rgba[i * 4 + 1] = sBytes[i * 4 + 1];
          out.rgba[i * 4 + 2] = sBytes[i * 4 + 0];
          out.rgba[i * 4 + 3] = sBytes[i * 4 + 3];
        }
      }
      pUnmap(vk_.device, mem);
      ok = true;
    } while (false);

    if (pool) pDestroyPool(vk_.device, pool, nullptr);
    if (buf) pDestroyBuf(vk_.device, buf, nullptr);
    if (mem) vk_.freeMemory(vk_.device, mem, nullptr);
    return ok;
  }

private:
  uint32_t findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags required, bool allowFallback) const {
    for (uint32_t t = 0; t < vk_.memory.memoryTypeCount; ++t) {
      if ((typeBits & (1u << t)) &&
          (vk_.memory.memoryTypes[t].propertyFlags & required) == required) {
        return t;
      }
    }
    if (allowFallback) {
      for (uint32_t t = 0; t < vk_.memory.memoryTypeCount; ++t) {
        if (typeBits & (1u << t)) return t;
      }
    }
    return UINT32_MAX;
  }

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
