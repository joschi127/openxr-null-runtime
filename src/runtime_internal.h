#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <dxgi1_6.h>
#include <d3d12.h>
#include <d3d11.h>

#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D12
#define XR_USE_GRAPHICS_API_D3D11
#define XR_USE_GRAPHICS_API_VULKAN
#define XR_NO_PROTOTYPES

#include <vulkan/vulkan.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace oxr_null {

constexpr XrSystemId kSystemId = 1;
constexpr uint32_t kMaxImageExtent = 8192;
constexpr uint32_t kDefaultSwapchainImages = 3;
constexpr float kDefaultHeadHeight = 1.65f;

struct Quat { float x = 0, y = 0, z = 0, w = 1; };
struct Vec3 { float x = 0, y = 0, z = 0; };
struct Pose { Quat q; Vec3 p; };

struct Settings {
  uint32_t width = 2292;
  uint32_t height = 1884;
  double rate = 90.0;
  uint32_t layers = XR_MIN_COMPOSITION_LAYERS_SUPPORTED;
  float ipdMeters = 0.064f;
  XrFovf fov[2] = {
    { -0.80f, 0.80f, 0.85f, -0.90f },
    { -0.80f, 0.80f, 0.85f, -0.90f },
  };
  std::string systemName = "OpenXR Null Headset";
  std::string logPath;
  std::string awayPath;
  std::string controlPath;
  std::string pipeName;
  std::string captureDir;
  uint32_t captureEvery = 0;
};

Settings readSettings();
const Settings& activeSettings();
void setActiveSettings(const Settings& s);

void logLine(const char* format, ...);

int64_t qpcFrequency();
int64_t nowNs();
XrTime qpcToXrTime(LARGE_INTEGER qpc);
LARGE_INTEGER xrTimeToQpc(XrTime time);
void sleepUntilNs(int64_t whenNs);

XrResult copyString(uint32_t capacity, uint32_t* count, char* out, const std::string& text);

template <typename T>
XrResult copyOut(uint32_t capacity, uint32_t* count, T* out, const T* source, uint32_t n) {
  if (!count)
    return XR_ERROR_VALIDATION_FAILURE;
  *count = n;
  if (!capacity)
    return XR_SUCCESS;
  if (capacity < n)
    return XR_ERROR_SIZE_INSUFFICIENT;
  for (uint32_t i = 0; i < n; i++)
    out[i] = source[i];
  return XR_SUCCESS;
}

struct ReadbackImage {
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t rowPitch = 0;
  std::vector<uint8_t> rgba;
};

bool writePngFile(const std::string& path, uint32_t width, uint32_t height,
    const uint8_t* rgba, uint32_t rowPitch);

class IGraphicsBackend {
public:
  virtual ~IGraphicsBackend() = default;
  virtual const char* name() const = 0;
  virtual void enumerateFormats(std::vector<int64_t>& out) const = 0;
  virtual bool formatSupported(int64_t format) const = 0;
  virtual XrResult createSwapchainImages(
      const XrSwapchainCreateInfo& info,
      uint32_t imageCount,
      std::vector<void*>& outHandles) = 0;
  virtual XrResult writeSwapchainImages(
      const std::vector<void*>& handles,
      uint32_t count,
      XrSwapchainImageBaseHeader* out) const = 0;
  virtual void destroySwapchainImage(void* handle) = 0;
  virtual bool readbackSwapchainImage(
      void* handle, uint32_t arrayIndex, uint32_t width, uint32_t height,
      int64_t format, ReadbackImage& out) {
    (void)handle; (void)arrayIndex; (void)width; (void)height; (void)format; (void)out;
    return false;
  }
};

// Runtime control channel (file + optional named pipe) for dynamic poses, actions, and captures.
struct ActionSnapshot {
  bool boolValue = false;
  float floatValue = 0.0f;
  XrVector2f vec2Value = { 0.0f, 0.0f };
  bool isActive = true;
  bool changedSinceLastSync = false;
  XrTime lastChangeTime = 0;
};

void controlStart(const Settings& s);
void controlStop();
void controlPoll();
Pose controlHeadPose();
Pose controlHandPose(int hand);  // 0 = left, 1 = right
void controlSyncActions(XrTime syncTime);
ActionSnapshot controlGetActionState(const std::string& actionName);
bool controlPopCaptureRequest(std::string& outPrefix);

bool selectDxgiAdapterLuid(LUID& outLuid, std::string& outName);

std::unique_ptr<IGraphicsBackend> createD3D12Backend(
    const XrGraphicsBindingD3D12KHR& binding, XrResult& outError);
std::unique_ptr<IGraphicsBackend> createD3D11Backend(
    const XrGraphicsBindingD3D11KHR& binding, XrResult& outError);
std::unique_ptr<IGraphicsBackend> createVulkanBackend(
    const XrGraphicsBindingVulkanKHR& binding, XrResult& outError);

XRAPI_ATTR XrResult XRAPI_CALL xrGetD3D12GraphicsRequirementsKHR(
    XrInstance instance, XrSystemId systemId,
    XrGraphicsRequirementsD3D12KHR* graphicsRequirements);

XRAPI_ATTR XrResult XRAPI_CALL xrGetD3D11GraphicsRequirementsKHR(
    XrInstance instance, XrSystemId systemId,
    XrGraphicsRequirementsD3D11KHR* graphicsRequirements);

XRAPI_ATTR XrResult XRAPI_CALL xrGetVulkanGraphicsRequirementsKHR(
    XrInstance instance, XrSystemId systemId,
    XrGraphicsRequirementsVulkanKHR* graphicsRequirements);

XRAPI_ATTR XrResult XRAPI_CALL xrGetVulkanInstanceExtensionsKHR(
    XrInstance instance, XrSystemId systemId,
    uint32_t bufferCapacityInput, uint32_t* bufferCountOutput, char* buffer);

XRAPI_ATTR XrResult XRAPI_CALL xrGetVulkanDeviceExtensionsKHR(
    XrInstance instance, XrSystemId systemId,
    uint32_t bufferCapacityInput, uint32_t* bufferCountOutput, char* buffer);

XRAPI_ATTR XrResult XRAPI_CALL xrGetVulkanGraphicsDeviceKHR(
    XrInstance instance, XrSystemId systemId,
    VkInstance vkInstance, VkPhysicalDevice* vkPhysicalDevice);

XRAPI_ATTR XrResult XRAPI_CALL xrCreateVulkanInstanceKHR(
    XrInstance instance, const XrVulkanInstanceCreateInfoKHR* createInfo,
    VkInstance* vulkanInstance, VkResult* vulkanResult);

XRAPI_ATTR XrResult XRAPI_CALL xrCreateVulkanDeviceKHR(
    XrInstance instance, const XrVulkanDeviceCreateInfoKHR* createInfo,
    VkDevice* vulkanDevice, VkResult* vulkanResult);

XRAPI_ATTR XrResult XRAPI_CALL xrGetVulkanGraphicsDevice2KHR(
    XrInstance instance, const XrVulkanGraphicsDeviceGetInfoKHR* getInfo,
    VkPhysicalDevice* vulkanPhysicalDevice);

XRAPI_ATTR XrResult XRAPI_CALL xrGetVulkanGraphicsRequirements2KHR(
    XrInstance instance, XrSystemId systemId,
    XrGraphicsRequirementsVulkan2KHR* graphicsRequirements);

}  // namespace oxr_null
