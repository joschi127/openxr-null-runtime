// openxr-null-runtime: A lightweight, dependency-free headless OpenXR 1.0 runtime
// for Windows (x64 and x86) supporting D3D12, D3D11, and Vulkan.
//
// MIT License â€” see LICENSE in the repository root.

#include "runtime_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace oxr_null {
namespace {

// ---------------------------------------------------------------- pose math

Quat mul(const Quat& a, const Quat& b) {
  return {
    a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
    a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
    a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
    a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
  };
}

Quat conj(const Quat& q) { return { -q.x, -q.y, -q.z, q.w }; }

Vec3 rotate(const Quat& q, const Vec3& v) {
  Quat r = mul(mul(q, { v.x, v.y, v.z, 0 }), conj(q));
  return { r.x, r.y, r.z };
}

Pose compose(const Pose& a, const Pose& b) {
  Vec3 p = rotate(a.q, b.p);
  return { mul(a.q, b.q), { a.p.x + p.x, a.p.y + p.y, a.p.z + p.z } };
}

Pose inverse(const Pose& a) {
  Quat q = conj(a.q);
  Vec3 p = rotate(q, a.p);
  return { q, { -p.x, -p.y, -p.z } };
}

Pose fromXr(const XrPosef& x) {
  Pose p;
  p.q = { x.orientation.x, x.orientation.y, x.orientation.z, x.orientation.w };
  p.p = { x.position.x, x.position.y, x.position.z };
  float n = std::sqrt(p.q.x * p.q.x + p.q.y * p.q.y + p.q.z * p.q.z + p.q.w * p.q.w);
  if (n > 0.0f) {
    p.q.x /= n; p.q.y /= n; p.q.z /= n; p.q.w /= n;
  } else {
    p.q = Quat();
  }
  return p;
}

XrPosef toXr(const Pose& p) {
  XrPosef x{};
  x.orientation = { p.q.x, p.q.y, p.q.z, p.q.w };
  x.position = { p.p.x, p.p.y, p.p.z };
  return x;
}

constexpr float kHeadHeight = kDefaultHeadHeight;

// ---------------------------------------------------------------- runtime objects

struct Instance;
struct Session;

enum class SpaceKind { Reference, Action };

struct Space {
  Session* session = nullptr;
  SpaceKind kind = SpaceKind::Reference;
  XrReferenceSpaceType reference = XR_REFERENCE_SPACE_TYPE_STAGE;
  int hand = -1;  // 0 left, 1 right
  Pose offset;
};

struct Swapchain {
  Session* session = nullptr;
  uint32_t width = 0;
  uint32_t height = 0;
  int64_t format = 0;
  std::vector<void*> images;
  uint32_t next = 0;
  std::deque<uint32_t> acquired;
  uint32_t lastReleasedIndex = 0;
  bool waited = false;
  bool released = false;
};

struct ActionSet {
  std::string name;
};

struct Action {
  ActionSet* set = nullptr;
  XrActionType type = XR_ACTION_TYPE_BOOLEAN_INPUT;
  std::string name;
};

struct RetiredImage {
  void* handle = nullptr;
  uint64_t frame = 0;
  int64_t time = 0;
};

struct Session {
  Instance* instance = nullptr;
  std::unique_ptr<IGraphicsBackend> backend;
  XrSessionState state = XR_SESSION_STATE_UNKNOWN;
  bool running = false;
  bool lost = false;

  int64_t nextWake = 0;
  int64_t period = 0;
  int64_t display = 0;
  bool waited = false;
  bool begun = false;

  int64_t windowStart = 0;
  uint64_t frames = 0;
  uint64_t framesTotal = 0;
  uint64_t layerSum = 0;
  uint32_t layerMax = 0;
  uint64_t refused = 0;
  uint64_t noProjection = 0;

  std::vector<Swapchain*> swapchains;
  std::vector<RetiredImage> retired;
};

struct Instance {
  bool d3d12Enabled = false;
  bool d3d11Enabled = false;
  bool vulkanEnabled = false;
  bool vulkan2Enabled = false;
  bool visibilityMaskEnabled = false;
  bool win32TimeEnabled = false;
  bool compositionLayerDepthEnabled = false;
  bool mndHeadlessEnabled = false;

  std::vector<std::string> paths;
  std::deque<XrEventDataBuffer> events;
  std::vector<std::unique_ptr<ActionSet>> actionSets;
  std::vector<std::unique_ptr<Action>> actions;
  XrPath profile = XR_NULL_PATH;
  Session* session = nullptr;
  bool lost = false;
};

std::vector<Space*> g_spaces;
std::recursive_mutex g_mutex;
Instance* g_instance = nullptr;

template <typename H, typename T>
H toXrHandle(T* object) {
  return (H)(uintptr_t)(object);
}

template <typename T, typename H>
T* fromXrHandle(H handle) {
  return reinterpret_cast<T*>((uintptr_t)(handle));
}

Swapchain* liveSwapchain(XrSwapchain handle) {
  Swapchain* chain = fromXrHandle<Swapchain>(handle);
  Session* s = g_instance ? g_instance->session : nullptr;
  return chain && s && std::find(s->swapchains.begin(), s->swapchains.end(), chain) != s->swapchains.end()
      ? chain
      : nullptr;
}

Space* liveSpace(XrSpace handle) {
  Space* space = fromXrHandle<Space>(handle);
  return space && std::find(g_spaces.begin(), g_spaces.end(), space) != g_spaces.end()
      ? space
      : nullptr;
}

void pushEvent(Instance* instance, const void* event, size_t size) {
  XrEventDataBuffer buffer{ XR_TYPE_EVENT_DATA_BUFFER };
  std::memcpy(&buffer, event, std::min(size, sizeof(buffer)));
  instance->events.push_back(buffer);
}

void setState(Session* session, XrSessionState state) {
  session->state = state;
  XrEventDataSessionStateChanged e{ XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED };
  e.session = toXrHandle<XrSession>(session);
  e.state = state;
  e.time = nowNs();
  pushEvent(session->instance, &e, sizeof(e));
}

// ---------------------------------------------------------------- headset away (OXR_NULL_AWAY)

enum class AwayMode { None, Session, Instance, Silent };

AwayMode g_away = AwayMode::None;
int64_t g_awayChecked = 0;

AwayMode readAway() {
  const std::string& path = activeSettings().awayPath;
  if (path.empty())
    return AwayMode::None;

  FILE* f = nullptr;
  if (fopen_s(&f, path.c_str(), "r") != 0 || !f)
    return AwayMode::None;

  char word[32] = {};
  int n = std::fscanf(f, "%31s", word);
  std::fclose(f);

  if (n == 1 && !std::strcmp(word, "instance"))
    return AwayMode::Instance;
  if (n == 1 && !std::strcmp(word, "silent"))
    return AwayMode::Silent;
  return AwayMode::Session;
}

void checkAway() {
  if (activeSettings().awayPath.empty())
    return;

  int64_t now = nowNs();
  if (g_awayChecked && now - g_awayChecked < 100000000LL)
    return;

  g_awayChecked = now;
  AwayMode mode = readAway();
  if (mode == g_away)
    return;

  AwayMode was = g_away;
  g_away = mode;

  if (mode == AwayMode::None) {
    logLine("headset back");
    return;
  }

  if (was != AwayMode::None)
    return;

  logLine("headset away (%s)", mode == AwayMode::Instance ? "instance lost"
      : mode == AwayMode::Silent ? "session lost, no event" : "session lost");

  if (!g_instance)
    return;

  if (mode == AwayMode::Instance) {
    g_instance->lost = true;
    XrEventDataInstanceLossPending e{ XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING };
    e.lossTime = now;
    pushEvent(g_instance, &e, sizeof(e));
  }

  if (Session* session = g_instance->session) {
    session->lost = true;
    if (mode == AwayMode::Session)
      setState(session, XR_SESSION_STATE_LOSS_PENDING);
  }
}

XrResult lostResult(const Session* session) {
  checkAway();
  if (g_instance && g_instance->lost)
    return XR_ERROR_INSTANCE_LOST;
  return session && session->lost ? XR_ERROR_SESSION_LOST : XR_SUCCESS;
}

XrPath stringToPath(Instance* instance, const char* text) {
  for (size_t i = 0; i < instance->paths.size(); ++i) {
    if (instance->paths[i] == text)
      return static_cast<XrPath>(i + 1);
  }
  instance->paths.emplace_back(text);
  return static_cast<XrPath>(instance->paths.size());
}

const std::string* pathString(Instance* instance, XrPath path) {
  return path && path <= instance->paths.size() ? &instance->paths[static_cast<size_t>(path - 1)] : nullptr;
}

int handOf(Instance* instance, XrPath path) {
  const std::string* s = pathString(instance, path);
  if (!s) return -1;
  if (*s == "/user/hand/left") return 0;
  if (*s == "/user/hand/right") return 1;
  return -1;
}

Pose spacePose(const Space* space) {
  Pose base;
  if (space->kind == SpaceKind::Reference) {
    if (space->reference == XR_REFERENCE_SPACE_TYPE_VIEW)
      base = controlHeadPose();
  } else {
    base = (space->hand == 0 || space->hand == 1)
        ? controlHandPose(space->hand)
        : controlHeadPose();
  }
  return compose(base, space->offset);
}

void destroySwapchainImages(Swapchain* chain) {
  if (!chain || !chain->session || !chain->session->backend)
    return;
  for (void* h : chain->images) {
    chain->session->backend->destroySwapchainImage(h);
  }
  chain->images.clear();
}

void freeRetired(Session* s, bool force) {
  if (!s || !s->backend)
    return;
  constexpr uint64_t kFrames = 8;
  constexpr int64_t kNs = 1000000000LL;
  int64_t now = nowNs();

  auto done = [&](const RetiredImage& r) {
    if (!force && (s->framesTotal < r.frame + kFrames || now < r.time + kNs))
      return false;
    s->backend->destroySwapchainImage(r.handle);
    return true;
  };
  s->retired.erase(std::remove_if(s->retired.begin(), s->retired.end(), done), s->retired.end());
}

// ---------------------------------------------------------------- extensions table

struct ExtensionDesc {
  const char* name;
  uint32_t version;
};

class HeadlessBackend final : public IGraphicsBackend {
public:
  const char* name() const override { return "Headless"; }
  void enumerateFormats(std::vector<int64_t>& out) const override { out.clear(); }
  bool formatSupported(int64_t) const override { return false; }
  XrResult createSwapchainImages(const XrSwapchainCreateInfo&, uint32_t, std::vector<void*>&) override {
    return XR_ERROR_FEATURE_UNSUPPORTED;
  }
  XrResult writeSwapchainImages(const std::vector<void*>&, uint32_t, XrSwapchainImageBaseHeader*) const override {
    return XR_ERROR_FEATURE_UNSUPPORTED;
  }
  void destroySwapchainImage(void*) override {}
};

constexpr ExtensionDesc kSupportedExtensions[] = {
  { XR_KHR_D3D12_ENABLE_EXTENSION_NAME, XR_KHR_D3D12_enable_SPEC_VERSION },
  { XR_KHR_D3D11_ENABLE_EXTENSION_NAME, XR_KHR_D3D11_enable_SPEC_VERSION },
  { XR_KHR_VULKAN_ENABLE_EXTENSION_NAME, XR_KHR_vulkan_enable_SPEC_VERSION },
  { XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME, XR_KHR_vulkan_enable2_SPEC_VERSION },
  { XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME, XR_KHR_composition_layer_depth_SPEC_VERSION },
  { XR_KHR_VISIBILITY_MASK_EXTENSION_NAME, XR_KHR_visibility_mask_SPEC_VERSION },
  { XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME,
    XR_KHR_win32_convert_performance_counter_time_SPEC_VERSION },
  { XR_MND_HEADLESS_EXTENSION_NAME, XR_MND_headless_SPEC_VERSION },
};

// ---------------------------------------------------------------- instance

XRAPI_ATTR XrResult XRAPI_CALL xrGetInstanceProcAddr(
    XrInstance instance, const char* name, PFN_xrVoidFunction* function);

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateApiLayerProperties(
    uint32_t capacity, uint32_t* count, XrApiLayerProperties*) {
  if (!count)
    return XR_ERROR_VALIDATION_FAILURE;
  *count = 0;
  (void)capacity;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateInstanceExtensionProperties(
    const char* layerName, uint32_t capacity, uint32_t* count, XrExtensionProperties* properties) {
  if (layerName)
    return XR_ERROR_API_LAYER_NOT_PRESENT;
  if (!count)
    return XR_ERROR_VALIDATION_FAILURE;

  constexpr uint32_t n = static_cast<uint32_t>(std::size(kSupportedExtensions));
  *count = n;
  if (!capacity)
    return XR_SUCCESS;
  if (capacity < n)
    return XR_ERROR_SIZE_INSUFFICIENT;

  for (uint32_t i = 0; i < n; ++i) {
    properties[i].type = XR_TYPE_EXTENSION_PROPERTIES;
    properties[i].next = nullptr;
    properties[i].extensionVersion = kSupportedExtensions[i].version;
    std::snprintf(properties[i].extensionName, XR_MAX_EXTENSION_NAME_SIZE, "%s",
        kSupportedExtensions[i].name);
  }
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroySession(XrSession session);

XRAPI_ATTR XrResult XRAPI_CALL xrCreateInstance(const XrInstanceCreateInfo* info, XrInstance* out) {
  if (!info || !out)
    return XR_ERROR_VALIDATION_FAILURE;

  XrVersion api = info->applicationInfo.apiVersion;
  if (XR_VERSION_MAJOR(api) != 1 || XR_VERSION_MINOR(api) > 1)
    return XR_ERROR_API_VERSION_UNSUPPORTED;

  bool d3d12 = false;
  bool d3d11 = false;
  bool vulkan = false;
  bool vulkan2 = false;
  bool visMask = false;
  bool win32Time = false;
  bool depthLayer = false;
  bool headless = false;

  for (uint32_t i = 0; i < info->enabledExtensionCount; ++i) {
    const char* ext = info->enabledExtensionNames[i];
    if (!ext)
      return XR_ERROR_EXTENSION_NOT_PRESENT;
    if (!std::strcmp(ext, XR_KHR_D3D12_ENABLE_EXTENSION_NAME)) d3d12 = true;
    else if (!std::strcmp(ext, XR_KHR_D3D11_ENABLE_EXTENSION_NAME)) d3d11 = true;
    else if (!std::strcmp(ext, XR_KHR_VULKAN_ENABLE_EXTENSION_NAME)) vulkan = true;
    else if (!std::strcmp(ext, XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME)) vulkan2 = true;
    else if (!std::strcmp(ext, XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME)) depthLayer = true;
    else if (!std::strcmp(ext, XR_KHR_VISIBILITY_MASK_EXTENSION_NAME)) visMask = true;
    else if (!std::strcmp(ext, XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME)) win32Time = true;
    else if (!std::strcmp(ext, XR_MND_HEADLESS_EXTENSION_NAME)) headless = true;
    else return XR_ERROR_EXTENSION_NOT_PRESENT;
  }

  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  if (g_instance)
    return XR_ERROR_LIMIT_REACHED;

  setActiveSettings(readSettings());
  g_away = AwayMode::None;
  g_awayChecked = 0;
  checkAway();

  if (g_away == AwayMode::Instance) {
    logLine("instance refused, the headset is away");
    return XR_ERROR_RUNTIME_UNAVAILABLE;
  }

  g_instance = new Instance();
  g_instance->d3d12Enabled = d3d12;
  g_instance->d3d11Enabled = d3d11;
  g_instance->vulkanEnabled = vulkan;
  g_instance->vulkan2Enabled = vulkan2;
  g_instance->visibilityMaskEnabled = visMask;
  g_instance->win32TimeEnabled = win32Time;
  g_instance->compositionLayerDepthEnabled = depthLayer;
  g_instance->mndHeadlessEnabled = headless;
  *out = toXrHandle<XrInstance>(g_instance);

  const Settings& s = activeSettings();
  controlStart(s);
  logLine("instance for '%s': eyes %ux%u, %.1f Hz%s, max layers %u, ipd %.1f mm",
      info->applicationInfo.applicationName, s.width, s.height, s.rate,
      s.rate > 0.0 ? "" : " (unpaced)", s.layers, s.ipdMeters * 1000.0f);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroyInstance(XrInstance instance) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Instance* i = fromXrHandle<Instance>(instance);
  if (!i || i != g_instance)
    return XR_ERROR_HANDLE_INVALID;

  if (i->session)
    xrDestroySession(toXrHandle<XrSession>(i->session));

  for (Space* space : g_spaces)
    delete space;
  g_spaces.clear();

  controlStop();
  delete i;
  g_instance = nullptr;
  logLine("instance destroyed");
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetInstanceProperties(XrInstance, XrInstanceProperties* properties) {
  if (!properties)
    return XR_ERROR_VALIDATION_FAILURE;
  properties->runtimeVersion = XR_MAKE_VERSION(0, 3, 0);
  std::snprintf(properties->runtimeName, XR_MAX_RUNTIME_NAME_SIZE, "%s", "OpenXR Null Runtime");
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrResultToString(
    XrInstance, XrResult value, char buffer[XR_MAX_RESULT_STRING_SIZE]) {
  const char* name = nullptr;
  switch (value) {
    case XR_SUCCESS: name = "XR_SUCCESS"; break;
    case XR_TIMEOUT_EXPIRED: name = "XR_TIMEOUT_EXPIRED"; break;
    case XR_EVENT_UNAVAILABLE: name = "XR_EVENT_UNAVAILABLE"; break;
    case XR_SESSION_NOT_FOCUSED: name = "XR_SESSION_NOT_FOCUSED"; break;
    case XR_FRAME_DISCARDED: name = "XR_FRAME_DISCARDED"; break;
    case XR_SPACE_BOUNDS_UNAVAILABLE: name = "XR_SPACE_BOUNDS_UNAVAILABLE"; break;
    case XR_ERROR_VALIDATION_FAILURE: name = "XR_ERROR_VALIDATION_FAILURE"; break;
    case XR_ERROR_RUNTIME_FAILURE: name = "XR_ERROR_RUNTIME_FAILURE"; break;
    case XR_ERROR_HANDLE_INVALID: name = "XR_ERROR_HANDLE_INVALID"; break;
    case XR_ERROR_INSTANCE_LOST: name = "XR_ERROR_INSTANCE_LOST"; break;
    case XR_ERROR_SESSION_LOST: name = "XR_ERROR_SESSION_LOST"; break;
    case XR_ERROR_SIZE_INSUFFICIENT: name = "XR_ERROR_SIZE_INSUFFICIENT"; break;
    case XR_ERROR_LAYER_LIMIT_EXCEEDED: name = "XR_ERROR_LAYER_LIMIT_EXCEEDED"; break;
    case XR_ERROR_CALL_ORDER_INVALID: name = "XR_ERROR_CALL_ORDER_INVALID"; break;
    case XR_ERROR_SESSION_NOT_RUNNING: name = "XR_ERROR_SESSION_NOT_RUNNING"; break;
    case XR_ERROR_SESSION_RUNNING: name = "XR_ERROR_SESSION_RUNNING"; break;
    case XR_ERROR_SESSION_NOT_READY: name = "XR_ERROR_SESSION_NOT_READY"; break;
    case XR_ERROR_FUNCTION_UNSUPPORTED: name = "XR_ERROR_FUNCTION_UNSUPPORTED"; break;
    case XR_ERROR_EXTENSION_NOT_PRESENT: name = "XR_ERROR_EXTENSION_NOT_PRESENT"; break;
    case XR_ERROR_GRAPHICS_DEVICE_INVALID: name = "XR_ERROR_GRAPHICS_DEVICE_INVALID"; break;
    case XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED: name = "XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED"; break;
    case XR_ERROR_PATH_INVALID: name = "XR_ERROR_PATH_INVALID"; break;
    case XR_ERROR_PATH_FORMAT_INVALID: name = "XR_ERROR_PATH_FORMAT_INVALID"; break;
    case XR_ERROR_LIMIT_REACHED: name = "XR_ERROR_LIMIT_REACHED"; break;
    case XR_ERROR_LAYER_INVALID: name = "XR_ERROR_LAYER_INVALID"; break;
    case XR_ERROR_SYSTEM_INVALID: name = "XR_ERROR_SYSTEM_INVALID"; break;
    case XR_ERROR_FORM_FACTOR_UNSUPPORTED: name = "XR_ERROR_FORM_FACTOR_UNSUPPORTED"; break;
    case XR_ERROR_FORM_FACTOR_UNAVAILABLE: name = "XR_ERROR_FORM_FACTOR_UNAVAILABLE"; break;
    case XR_ERROR_API_VERSION_UNSUPPORTED: name = "XR_ERROR_API_VERSION_UNSUPPORTED"; break;
    case XR_ERROR_API_LAYER_NOT_PRESENT: name = "XR_ERROR_API_LAYER_NOT_PRESENT"; break;
    case XR_ERROR_REFERENCE_SPACE_UNSUPPORTED: name = "XR_ERROR_REFERENCE_SPACE_UNSUPPORTED"; break;
    case XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED: name = "XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED"; break;
    case XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED: name = "XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED"; break;
    case XR_ERROR_RUNTIME_UNAVAILABLE: name = "XR_ERROR_RUNTIME_UNAVAILABLE"; break;
    default: break;
  }

  if (name)
    std::snprintf(buffer, XR_MAX_RESULT_STRING_SIZE, "%s", name);
  else
    std::snprintf(buffer, XR_MAX_RESULT_STRING_SIZE, "%s_%d",
        XR_SUCCEEDED(value) ? "XR_UNKNOWN_SUCCESS" : "XR_UNKNOWN_FAILURE", static_cast<int>(value));
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrStructureTypeToString(
    XrInstance, XrStructureType value, char buffer[XR_MAX_STRUCTURE_NAME_SIZE]) {
  std::snprintf(buffer, XR_MAX_STRUCTURE_NAME_SIZE, "XR_TYPE_%d", static_cast<int>(value));
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrPollEvent(XrInstance instance, XrEventDataBuffer* event) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Instance* i = fromXrHandle<Instance>(instance);
  if (!i || i != g_instance || !event)
    return XR_ERROR_HANDLE_INVALID;

  checkAway();
  if (i->events.empty())
    return i->lost ? XR_ERROR_INSTANCE_LOST : XR_EVENT_UNAVAILABLE;

  *event = i->events.front();
  i->events.pop_front();
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrStringToPath(XrInstance instance, const char* text, XrPath* path) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Instance* i = fromXrHandle<Instance>(instance);
  if (!i || !text || !path)
    return XR_ERROR_VALIDATION_FAILURE;
  if (text[0] != '/')
    return XR_ERROR_PATH_FORMAT_INVALID;

  *path = stringToPath(i, text);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrPathToString(
    XrInstance instance, XrPath path, uint32_t capacity, uint32_t* count, char* buffer) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Instance* i = fromXrHandle<Instance>(instance);
  const std::string* s = i ? pathString(i, path) : nullptr;
  if (!s)
    return XR_ERROR_PATH_INVALID;
  return copyString(capacity, count, buffer, *s);
}

// ---------------------------------------------------------------- system

XRAPI_ATTR XrResult XRAPI_CALL xrGetSystem(
    XrInstance instance, const XrSystemGetInfo* info, XrSystemId* system) {
  if (!info || !system)
    return XR_ERROR_VALIDATION_FAILURE;
  if (info->formFactor != XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY)
    return XR_ERROR_FORM_FACTOR_UNSUPPORTED;

  {
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    checkAway();
    if (g_instance && g_instance->lost &&
        fromXrHandle<Instance>(instance) == g_instance) {
      return XR_ERROR_INSTANCE_LOST;
    }
    if (g_away != AwayMode::None)
      return XR_ERROR_FORM_FACTOR_UNAVAILABLE;
  }

  *system = kSystemId;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetSystemProperties(
    XrInstance, XrSystemId system, XrSystemProperties* properties) {
  if (system != kSystemId || !properties)
    return XR_ERROR_SYSTEM_INVALID;

  const Settings& s = activeSettings();
  properties->systemId = kSystemId;
  properties->vendorId = 0;
  std::snprintf(properties->systemName, XR_MAX_SYSTEM_NAME_SIZE, "%s", s.systemName.c_str());
  properties->graphicsProperties.maxSwapchainImageWidth = kMaxImageExtent;
  properties->graphicsProperties.maxSwapchainImageHeight = kMaxImageExtent;
  properties->graphicsProperties.maxLayerCount = s.layers;
  properties->trackingProperties.orientationTracking = XR_TRUE;
  properties->trackingProperties.positionTracking = XR_TRUE;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateViewConfigurations(
    XrInstance, XrSystemId system, uint32_t capacity, uint32_t* count, XrViewConfigurationType* types) {
  if (system != kSystemId)
    return XR_ERROR_SYSTEM_INVALID;
  const XrViewConfigurationType stereo = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
  return copyOut(capacity, count, types, &stereo, 1);
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetViewConfigurationProperties(
    XrInstance, XrSystemId system, XrViewConfigurationType type, XrViewConfigurationProperties* properties) {
  if (system != kSystemId)
    return XR_ERROR_SYSTEM_INVALID;
  if (type != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
    return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
  if (!properties)
    return XR_ERROR_VALIDATION_FAILURE;

  properties->viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
  properties->fovMutable = XR_FALSE;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateViewConfigurationViews(
    XrInstance, XrSystemId system, XrViewConfigurationType type,
    uint32_t capacity, uint32_t* count, XrViewConfigurationView* views) {
  if (system != kSystemId)
    return XR_ERROR_SYSTEM_INVALID;
  if (type != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
    return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
  if (!count)
    return XR_ERROR_VALIDATION_FAILURE;

  *count = 2;
  if (!capacity)
    return XR_SUCCESS;
  if (capacity < 2)
    return XR_ERROR_SIZE_INSUFFICIENT;

  const Settings& s = activeSettings();
  for (uint32_t i = 0; i < 2; ++i) {
    views[i].recommendedImageRectWidth = s.width;
    views[i].recommendedImageRectHeight = s.height;
    views[i].maxImageRectWidth = kMaxImageExtent;
    views[i].maxImageRectHeight = kMaxImageExtent;
    views[i].recommendedSwapchainSampleCount = 1;
    views[i].maxSwapchainSampleCount = 1;
  }
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateEnvironmentBlendModes(
    XrInstance, XrSystemId system, XrViewConfigurationType type,
    uint32_t capacity, uint32_t* count, XrEnvironmentBlendMode* modes) {
  if (system != kSystemId)
    return XR_ERROR_SYSTEM_INVALID;
  if (type != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
    return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
  const XrEnvironmentBlendMode opaque = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  return copyOut(capacity, count, modes, &opaque, 1);
}

// ---------------------------------------------------------------- extensions (visibility mask, win32 time)

XRAPI_ATTR XrResult XRAPI_CALL xrGetVisibilityMaskKHR(
    XrSession session, XrViewConfigurationType viewConfigurationType, uint32_t viewIndex,
    XrVisibilityMaskTypeKHR visibilityMaskType, XrVisibilityMaskKHR* visibilityMask) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Session* s = fromXrHandle<Session>(session);
  if (!s || !g_instance || g_instance->session != s)
    return XR_ERROR_HANDLE_INVALID;
  if (!g_instance->visibilityMaskEnabled)
    return XR_ERROR_FUNCTION_UNSUPPORTED;
  if (viewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
    return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
  if (viewIndex >= 2 || !visibilityMask)
    return XR_ERROR_VALIDATION_FAILURE;
  if (visibilityMaskType != XR_VISIBILITY_MASK_TYPE_HIDDEN_TRIANGLE_MESH_KHR &&
      visibilityMaskType != XR_VISIBILITY_MASK_TYPE_VISIBLE_TRIANGLE_MESH_KHR &&
      visibilityMaskType != XR_VISIBILITY_MASK_TYPE_LINE_LOOP_KHR) {
    return XR_ERROR_VALIDATION_FAILURE;
  }

  visibilityMask->vertexCountOutput = 0;
  visibilityMask->indexCountOutput = 0;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrConvertWin32PerformanceCounterToTimeKHR(
    XrInstance instance, const LARGE_INTEGER* performanceCounter, XrTime* time) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Instance* i = fromXrHandle<Instance>(instance);
  if (!i || i != g_instance)
    return XR_ERROR_HANDLE_INVALID;
  if (!i->win32TimeEnabled)
    return XR_ERROR_FUNCTION_UNSUPPORTED;
  if (!performanceCounter || !time)
    return XR_ERROR_VALIDATION_FAILURE;

  *time = qpcToXrTime(*performanceCounter);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrConvertTimeToWin32PerformanceCounterKHR(
    XrInstance instance, XrTime time, LARGE_INTEGER* performanceCounter) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Instance* i = fromXrHandle<Instance>(instance);
  if (!i || i != g_instance)
    return XR_ERROR_HANDLE_INVALID;
  if (!i->win32TimeEnabled)
    return XR_ERROR_FUNCTION_UNSUPPORTED;
  if (!performanceCounter || time <= 0)
    return XR_ERROR_VALIDATION_FAILURE;

  *performanceCounter = xrTimeToQpc(time);
  return XR_SUCCESS;
}

// ---------------------------------------------------------------- session

XRAPI_ATTR XrResult XRAPI_CALL xrCreateSession(
    XrInstance instance, const XrSessionCreateInfo* info, XrSession* out) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Instance* i = fromXrHandle<Instance>(instance);
  if (!i || i != g_instance || !info || !out)
    return XR_ERROR_HANDLE_INVALID;
  if (info->systemId != kSystemId)
    return XR_ERROR_SYSTEM_INVALID;
  if (i->session)
    return XR_ERROR_LIMIT_REACHED;
  if (XrResult lost = lostResult(nullptr); lost != XR_SUCCESS)
    return lost;
  if (g_away != AwayMode::None)
    return XR_ERROR_SYSTEM_INVALID;

  std::unique_ptr<IGraphicsBackend> backend;
  XrResult backendErr = XR_ERROR_GRAPHICS_DEVICE_INVALID;

  for (auto* next = static_cast<const XrBaseInStructure*>(info->next); next; next = next->next) {
    if (next->type == XR_TYPE_GRAPHICS_BINDING_D3D12_KHR) {
      if (!i->d3d12Enabled)
        return XR_ERROR_GRAPHICS_DEVICE_INVALID;
      backend = createD3D12Backend(*reinterpret_cast<const XrGraphicsBindingD3D12KHR*>(next), backendErr);
      break;
    }
    if (next->type == XR_TYPE_GRAPHICS_BINDING_D3D11_KHR) {
      if (!i->d3d11Enabled)
        return XR_ERROR_GRAPHICS_DEVICE_INVALID;
      backend = createD3D11Backend(*reinterpret_cast<const XrGraphicsBindingD3D11KHR*>(next), backendErr);
      break;
    }
    if (next->type == XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR) {
      if (!i->vulkanEnabled && !i->vulkan2Enabled)
        return XR_ERROR_GRAPHICS_DEVICE_INVALID;
      backend = createVulkanBackend(*reinterpret_cast<const XrGraphicsBindingVulkanKHR*>(next), backendErr);
      break;
    }
  }

  if (!backend) {
    if (i->mndHeadlessEnabled && !info->next) {
      backend = std::make_unique<HeadlessBackend>();
    } else {
      return backendErr;
    }
  }

  auto session = std::make_unique<Session>();
  session->instance = i;
  session->backend = std::move(backend);

  double rate = activeSettings().rate;
  session->period = rate > 0.0 ? static_cast<int64_t>(1e9 / rate) : static_cast<int64_t>(1e9 / 90.0);

  const char* backendName = session->backend->name();
  i->session = session.release();
  *out = toXrHandle<XrSession>(i->session);

  setState(i->session, XR_SESSION_STATE_IDLE);
  setState(i->session, XR_SESSION_STATE_READY);
  logLine("session created (%s)", backendName);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroySession(XrSession session) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Session* s = fromXrHandle<Session>(session);
  if (!s || !g_instance || g_instance->session != s)
    return XR_ERROR_HANDLE_INVALID;

  logLine("session destroyed after %llu frames, %llu refused",
      static_cast<unsigned long long>(s->framesTotal),
      static_cast<unsigned long long>(s->refused));

  for (Swapchain* chain : s->swapchains) {
    destroySwapchainImages(chain);
    delete chain;
  }
  s->swapchains.clear();
  freeRetired(s, true);

  for (auto it = g_spaces.begin(); it != g_spaces.end();) {
    if ((*it)->session == s) {
      delete *it;
      it = g_spaces.erase(it);
    } else {
      ++it;
    }
  }

  XrSession handle = toXrHandle<XrSession>(s);
  auto stale = [&](const XrEventDataBuffer& e) {
    return e.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED &&
           reinterpret_cast<const XrEventDataSessionStateChanged&>(e).session == handle;
  };
  g_instance->events.erase(
      std::remove_if(g_instance->events.begin(), g_instance->events.end(), stale),
      g_instance->events.end());

  g_instance->session = nullptr;
  delete s;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrBeginSession(XrSession session, const XrSessionBeginInfo* info) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Session* s = fromXrHandle<Session>(session);
  if (!s || !g_instance || g_instance->session != s || !info)
    return XR_ERROR_HANDLE_INVALID;
  if (XrResult lost = lostResult(s); lost != XR_SUCCESS)
    return lost;
  if (s->running)
    return XR_ERROR_SESSION_RUNNING;
  if (s->state != XR_SESSION_STATE_READY)
    return XR_ERROR_SESSION_NOT_READY;
  if (info->primaryViewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
    return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;

  s->running = true;
  s->nextWake = nowNs();
  s->windowStart = s->nextWake;
  setState(s, XR_SESSION_STATE_SYNCHRONIZED);
  setState(s, XR_SESSION_STATE_VISIBLE);
  setState(s, XR_SESSION_STATE_FOCUSED);
  logLine("session running");
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEndSession(XrSession session) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Session* s = fromXrHandle<Session>(session);
  if (!s || !g_instance || g_instance->session != s)
    return XR_ERROR_HANDLE_INVALID;
  if (!s->running)
    return XR_ERROR_SESSION_NOT_RUNNING;

  s->running = false;
  s->waited = false;
  s->begun = false;
  setState(s, XR_SESSION_STATE_IDLE);
  logLine("session ended");
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrRequestExitSession(XrSession session) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Session* s = fromXrHandle<Session>(session);
  if (!s || !g_instance || g_instance->session != s)
    return XR_ERROR_HANDLE_INVALID;
  if (!s->running)
    return XR_ERROR_SESSION_NOT_RUNNING;

  setState(s, XR_SESSION_STATE_STOPPING);
  return XR_SUCCESS;
}

// ---------------------------------------------------------------- spaces

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateReferenceSpaces(
    XrSession, uint32_t capacity, uint32_t* count, XrReferenceSpaceType* spaces) {
  const XrReferenceSpaceType types[] = {
    XR_REFERENCE_SPACE_TYPE_VIEW,
    XR_REFERENCE_SPACE_TYPE_LOCAL,
    XR_REFERENCE_SPACE_TYPE_STAGE,
  };
  return copyOut(capacity, count, spaces, types, 3);
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetReferenceSpaceBoundsRect(
    XrSession session, XrReferenceSpaceType referenceSpaceType, XrExtent2Df* bounds) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Session* s = fromXrHandle<Session>(session);
  if (!s || !g_instance || g_instance->session != s)
    return XR_ERROR_HANDLE_INVALID;
  if (!bounds)
    return XR_ERROR_VALIDATION_FAILURE;
  if (referenceSpaceType != XR_REFERENCE_SPACE_TYPE_VIEW &&
      referenceSpaceType != XR_REFERENCE_SPACE_TYPE_LOCAL &&
      referenceSpaceType != XR_REFERENCE_SPACE_TYPE_STAGE) {
    return XR_ERROR_REFERENCE_SPACE_UNSUPPORTED;
  }
  bounds->width = 0.0f;
  bounds->height = 0.0f;
  return XR_SPACE_BOUNDS_UNAVAILABLE;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateReferenceSpace(
    XrSession session, const XrReferenceSpaceCreateInfo* info, XrSpace* out) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  if (!info || !out)
    return XR_ERROR_VALIDATION_FAILURE;
  if (info->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_VIEW &&
      info->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_LOCAL &&
      info->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_STAGE) {
    return XR_ERROR_REFERENCE_SPACE_UNSUPPORTED;
  }

  auto* space = new Space();
  space->session = fromXrHandle<Session>(session);
  space->kind = SpaceKind::Reference;
  space->reference = info->referenceSpaceType;
  space->offset = fromXr(info->poseInReferenceSpace);

  if (space->reference == XR_REFERENCE_SPACE_TYPE_LOCAL)
    space->offset = compose({ {}, { 0.0f, kHeadHeight, 0.0f } }, space->offset);

  g_spaces.push_back(space);
  *out = toXrHandle<XrSpace>(space);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateActionSpace(
    XrSession session, const XrActionSpaceCreateInfo* info, XrSpace* out) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  if (!info || !out || !g_instance)
    return XR_ERROR_VALIDATION_FAILURE;

  auto* space = new Space();
  space->session = fromXrHandle<Session>(session);
  space->kind = SpaceKind::Action;
  space->hand = handOf(g_instance, info->subactionPath);
  space->offset = fromXr(info->poseInActionSpace);
  g_spaces.push_back(space);
  *out = toXrHandle<XrSpace>(space);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroySpace(XrSpace space) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Space* s = liveSpace(space);
  if (!s)
    return XR_ERROR_HANDLE_INVALID;

  g_spaces.erase(std::find(g_spaces.begin(), g_spaces.end(), s));
  delete s;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrLocateSpace(
    XrSpace space, XrSpace baseSpace, XrTime, XrSpaceLocation* location) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Space* s = liveSpace(space);
  Space* b = liveSpace(baseSpace);
  if (!s || !b || !location)
    return XR_ERROR_HANDLE_INVALID;

  Pose relative = compose(inverse(spacePose(b)), spacePose(s));
  location->pose = toXr(relative);
  location->locationFlags =
      XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT |
      XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT;

  for (auto* next = static_cast<XrBaseOutStructure*>(location->next); next; next = next->next) {
    if (next->type == XR_TYPE_SPACE_VELOCITY) {
      auto* v = reinterpret_cast<XrSpaceVelocity*>(next);
      v->velocityFlags = XR_SPACE_VELOCITY_LINEAR_VALID_BIT | XR_SPACE_VELOCITY_ANGULAR_VALID_BIT;
      v->linearVelocity = { 0, 0, 0 };
      v->angularVelocity = { 0, 0, 0 };
    }
  }
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrLocateViews(
    XrSession session, const XrViewLocateInfo* info, XrViewState* state,
    uint32_t capacity, uint32_t* count, XrView* views) {
  if (!info || !state || !count)
    return XR_ERROR_VALIDATION_FAILURE;

  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Session* s = fromXrHandle<Session>(session);
  if (s && g_instance && g_instance->session == s) {
    if (XrResult lost = lostResult(s); lost != XR_SUCCESS)
      return lost;
  }

  if (info->viewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
    return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;

  Space* base = liveSpace(info->space);
  if (!base)
    return XR_ERROR_HANDLE_INVALID;

  *count = 2;
  state->viewStateFlags =
      XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT |
      XR_VIEW_STATE_ORIENTATION_TRACKED_BIT | XR_VIEW_STATE_POSITION_TRACKED_BIT;

  if (!capacity)
    return XR_SUCCESS;
  if (capacity < 2)
    return XR_ERROR_SIZE_INSUFFICIENT;

  controlPoll();
  const Settings& cfg = activeSettings();
  const float halfIpd = cfg.ipdMeters * 0.5f;
  const Pose head = controlHeadPose();
  Pose toBase = inverse(spacePose(base));

  for (uint32_t i = 0; i < 2; ++i) {
    Pose eye = compose(head, { {}, { i ? halfIpd : -halfIpd, 0.0f, 0.0f } });
    views[i].type = XR_TYPE_VIEW;
    views[i].next = nullptr;
    views[i].pose = toXr(compose(toBase, eye));
    views[i].fov = cfg.fov[i];
  }
  return XR_SUCCESS;
}

// ---------------------------------------------------------------- actions

XRAPI_ATTR XrResult XRAPI_CALL xrCreateActionSet(
    XrInstance instance, const XrActionSetCreateInfo* info, XrActionSet* out) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Instance* i = fromXrHandle<Instance>(instance);
  if (!i || !info || !out)
    return XR_ERROR_VALIDATION_FAILURE;

  i->actionSets.push_back(std::make_unique<ActionSet>());
  i->actionSets.back()->name = info->actionSetName;
  *out = toXrHandle<XrActionSet>(i->actionSets.back().get());
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroyActionSet(XrActionSet set) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  ActionSet* s = fromXrHandle<ActionSet>(set);
  if (!s || !g_instance)
    return XR_ERROR_HANDLE_INVALID;

  auto& actions = g_instance->actions;
  actions.erase(std::remove_if(actions.begin(), actions.end(),
      [s](const auto& a) { return a->set == s; }), actions.end());
  auto& sets = g_instance->actionSets;
  sets.erase(std::remove_if(sets.begin(), sets.end(),
      [s](const auto& a) { return a.get() == s; }), sets.end());
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateAction(
    XrActionSet set, const XrActionCreateInfo* info, XrAction* out) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  if (!g_instance || !info || !out)
    return XR_ERROR_VALIDATION_FAILURE;

  g_instance->actions.push_back(std::make_unique<Action>());
  Action* a = g_instance->actions.back().get();
  a->set = fromXrHandle<ActionSet>(set);
  a->type = info->actionType;
  a->name = info->actionName;
  *out = toXrHandle<XrAction>(a);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroyAction(XrAction action) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Action* a = fromXrHandle<Action>(action);
  if (!a || !g_instance)
    return XR_ERROR_HANDLE_INVALID;

  auto& actions = g_instance->actions;
  actions.erase(std::remove_if(actions.begin(), actions.end(),
      [a](const auto& x) { return x.get() == a; }), actions.end());
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrSuggestInteractionProfileBindings(
    XrInstance instance, const XrInteractionProfileSuggestedBinding* info) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Instance* i = fromXrHandle<Instance>(instance);
  if (!i || !info || !pathString(i, info->interactionProfile))
    return XR_ERROR_PATH_INVALID;

  if (!i->profile)
    i->profile = info->interactionProfile;

  logLine("bindings suggested for %s, %u inputs",
      pathString(i, info->interactionProfile)->c_str(), info->countSuggestedBindings);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrAttachSessionActionSets(
    XrSession session, const XrSessionActionSetsAttachInfo*) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Session* s = fromXrHandle<Session>(session);
  if (!s || !g_instance)
    return XR_ERROR_HANDLE_INVALID;

  XrEventDataInteractionProfileChanged e{ XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED };
  e.session = session;
  pushEvent(g_instance, &e, sizeof(e));
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetCurrentInteractionProfile(
    XrSession, XrPath topLevelUserPath, XrInteractionProfileState* state) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  if (!g_instance || !state)
    return XR_ERROR_VALIDATION_FAILURE;

  state->interactionProfile = handOf(g_instance, topLevelUserPath) >= 0 ? g_instance->profile : XR_NULL_PATH;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrSyncActions(XrSession session, const XrActionsSyncInfo*) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Session* s = fromXrHandle<Session>(session);
  if (!s || !g_instance || g_instance->session != s)
    return XR_ERROR_HANDLE_INVALID;
  if (XrResult lost = lostResult(s); lost != XR_SUCCESS)
    return lost;
  controlSyncActions(nowNs());
  return XR_SUCCESS;
}

Action* liveAction(XrAction handle) {
  if (!g_instance) return nullptr;
  Action* a = fromXrHandle<Action>(handle);
  for (const auto& up : g_instance->actions) {
    if (up.get() == a) return a;
  }
  return nullptr;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetActionStateBoolean(
    XrSession, const XrActionStateGetInfo* info, XrActionStateBoolean* state) {
  if (!info || !state) return XR_ERROR_VALIDATION_FAILURE;
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Action* a = liveAction(info->action);
  ActionSnapshot snap = a ? controlGetActionState(a->name) : ActionSnapshot{};
  state->currentState = snap.boolValue ? XR_TRUE : XR_FALSE;
  state->changedSinceLastSync = snap.changedSinceLastSync ? XR_TRUE : XR_FALSE;
  state->lastChangeTime = snap.lastChangeTime;
  state->isActive = snap.isActive ? XR_TRUE : XR_FALSE;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetActionStateFloat(
    XrSession, const XrActionStateGetInfo* info, XrActionStateFloat* state) {
  if (!info || !state) return XR_ERROR_VALIDATION_FAILURE;
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Action* a = liveAction(info->action);
  ActionSnapshot snap = a ? controlGetActionState(a->name) : ActionSnapshot{};
  state->currentState = snap.floatValue;
  state->changedSinceLastSync = snap.changedSinceLastSync ? XR_TRUE : XR_FALSE;
  state->lastChangeTime = snap.lastChangeTime;
  state->isActive = snap.isActive ? XR_TRUE : XR_FALSE;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetActionStateVector2f(
    XrSession, const XrActionStateGetInfo* info, XrActionStateVector2f* state) {
  if (!info || !state) return XR_ERROR_VALIDATION_FAILURE;
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Action* a = liveAction(info->action);
  ActionSnapshot snap = a ? controlGetActionState(a->name) : ActionSnapshot{};
  state->currentState = snap.vec2Value;
  state->changedSinceLastSync = snap.changedSinceLastSync ? XR_TRUE : XR_FALSE;
  state->lastChangeTime = snap.lastChangeTime;
  state->isActive = snap.isActive ? XR_TRUE : XR_FALSE;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetActionStatePose(
    XrSession, const XrActionStateGetInfo* info, XrActionStatePose* state) {
  if (!info || !state) return XR_ERROR_VALIDATION_FAILURE;
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Action* a = liveAction(info->action);
  ActionSnapshot snap = a ? controlGetActionState(a->name) : ActionSnapshot{};
  state->isActive = snap.isActive ? XR_TRUE : XR_FALSE;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrApplyHapticFeedback(
    XrSession, const XrHapticActionInfo*, const XrHapticBaseHeader*) {
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrStopHapticFeedback(XrSession, const XrHapticActionInfo*) {
  return XR_SUCCESS;
}

// ---------------------------------------------------------------- swapchains

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateSwapchainFormats(
    XrSession session, uint32_t capacity, uint32_t* count, int64_t* formats) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Session* s = fromXrHandle<Session>(session);
  if (!s || !g_instance || g_instance->session != s || !s->backend)
    return XR_ERROR_HANDLE_INVALID;

  std::vector<int64_t> supported;
  s->backend->enumerateFormats(supported);
  return copyOut(capacity, count, formats, supported.data(), static_cast<uint32_t>(supported.size()));
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateSwapchain(
    XrSession session, const XrSwapchainCreateInfo* info, XrSwapchain* out) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Session* s = fromXrHandle<Session>(session);
  if (!s || !g_instance || g_instance->session != s || !s->backend || !info || !out)
    return XR_ERROR_HANDLE_INVALID;

  if (!s->backend->formatSupported(info->format))
    return XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED;

  if (!info->width || !info->height || info->width > kMaxImageExtent ||
      info->height > kMaxImageExtent || info->faceCount != 1 || info->arraySize < 1) {
    return XR_ERROR_VALIDATION_FAILURE;
  }

  auto chain = std::make_unique<Swapchain>();
  chain->session = s;
  chain->width = info->width;
  chain->height = info->height;
  chain->format = info->format;

  const uint32_t imageCount = (info->createFlags & XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT)
      ? 1u
      : kDefaultSwapchainImages;

  XrResult r = s->backend->createSwapchainImages(*info, imageCount, chain->images);
  if (XR_FAILED(r))
    return r;

  logLine("swapchain %ux%u format %lld array=%u (%s)",
      info->width, info->height, static_cast<long long>(info->format),
      info->arraySize, s->backend->name());
  s->swapchains.push_back(chain.get());
  *out = toXrHandle<XrSwapchain>(chain.release());
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroySwapchain(XrSwapchain swapchain) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Swapchain* chain = liveSwapchain(swapchain);
  if (!chain)
    return XR_ERROR_HANDLE_INVALID;

  Session* s = chain->session;
  for (void* h : chain->images)
    s->retired.push_back({ h, s->framesTotal, nowNs() });

  s->swapchains.erase(std::find(s->swapchains.begin(), s->swapchains.end(), chain));
  delete chain;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateSwapchainImages(
    XrSwapchain swapchain, uint32_t capacity, uint32_t* count, XrSwapchainImageBaseHeader* images) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Swapchain* chain = liveSwapchain(swapchain);
  if (!chain || !count)
    return XR_ERROR_HANDLE_INVALID;

  *count = static_cast<uint32_t>(chain->images.size());
  if (!capacity)
    return XR_SUCCESS;
  if (capacity < *count)
    return XR_ERROR_SIZE_INSUFFICIENT;
  if (!images)
    return XR_ERROR_VALIDATION_FAILURE;

  return chain->session->backend->writeSwapchainImages(chain->images, *count, images);
}

XRAPI_ATTR XrResult XRAPI_CALL xrAcquireSwapchainImage(
    XrSwapchain swapchain, const XrSwapchainImageAcquireInfo*, uint32_t* index) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Swapchain* chain = liveSwapchain(swapchain);
  if (!chain || !index)
    return XR_ERROR_HANDLE_INVALID;
  if (chain->acquired.size() >= chain->images.size())
    return XR_ERROR_CALL_ORDER_INVALID;

  *index = chain->next;
  chain->acquired.push_back(chain->next);
  chain->next = (chain->next + 1) % static_cast<uint32_t>(chain->images.size());
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrWaitSwapchainImage(
    XrSwapchain swapchain, const XrSwapchainImageWaitInfo*) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Swapchain* chain = liveSwapchain(swapchain);
  if (!chain)
    return XR_ERROR_HANDLE_INVALID;
  if (chain->acquired.empty() || chain->waited)
    return XR_ERROR_CALL_ORDER_INVALID;

  chain->waited = true;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrReleaseSwapchainImage(
    XrSwapchain swapchain, const XrSwapchainImageReleaseInfo*) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Swapchain* chain = liveSwapchain(swapchain);
  if (!chain)
    return XR_ERROR_HANDLE_INVALID;
  if (!chain->waited)
    return XR_ERROR_CALL_ORDER_INVALID;

  chain->lastReleasedIndex = chain->acquired.front();
  chain->acquired.pop_front();
  chain->waited = false;
  chain->released = true;
  return XR_SUCCESS;
}

// ---------------------------------------------------------------- frames

void logWindow(Session* s, int64_t now) {
  double seconds = static_cast<double>(now - s->windowStart) * 1e-9;
  if (seconds < 10.0)
    return;

  logLine("frames: %.1f/s, layers %.1f avg / %u max, %llu refused, %llu no-eyes (total %llu)",
      static_cast<double>(s->frames) / seconds,
      s->frames ? static_cast<double>(s->layerSum) / static_cast<double>(s->frames) : 0.0,
      s->layerMax,
      static_cast<unsigned long long>(s->refused),
      static_cast<unsigned long long>(s->noProjection),
      static_cast<unsigned long long>(s->framesTotal));

  s->windowStart = now;
  s->frames = 0;
  s->layerSum = 0;
  s->layerMax = 0;
}

XRAPI_ATTR XrResult XRAPI_CALL xrWaitFrame(
    XrSession session, const XrFrameWaitInfo*, XrFrameState* state) {
  int64_t wake = 0;
  int64_t period = 0;

  {
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    Session* s = fromXrHandle<Session>(session);
    if (!s || !g_instance || g_instance->session != s || !state)
      return XR_ERROR_HANDLE_INVALID;
    if (XrResult lost = lostResult(s); lost != XR_SUCCESS)
      return lost;
    if (!s->running)
      return XR_ERROR_SESSION_NOT_RUNNING;

    period = s->period;
    int64_t now = nowNs();
    if (activeSettings().rate > 0.0) {
      if (s->nextWake < now - period)
        s->nextWake = now;
      wake = s->nextWake;
      s->nextWake += period;
    }
  }

  if (wake)
    sleepUntilNs(wake);

  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Session* s = fromXrHandle<Session>(session);
  if (!s || !g_instance || g_instance->session != s)
    return XR_ERROR_HANDLE_INVALID;

  s->display = nowNs() + period;
  s->waited = true;

  state->predictedDisplayTime = s->display;
  state->predictedDisplayPeriod = period;
  state->shouldRender =
      (s->state == XR_SESSION_STATE_VISIBLE || s->state == XR_SESSION_STATE_FOCUSED)
          ? XR_TRUE
          : XR_FALSE;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrBeginFrame(XrSession session, const XrFrameBeginInfo*) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Session* s = fromXrHandle<Session>(session);
  if (!s || !g_instance || g_instance->session != s)
    return XR_ERROR_HANDLE_INVALID;
  if (XrResult lost = lostResult(s); lost != XR_SUCCESS)
    return lost;
  if (!s->running)
    return XR_ERROR_SESSION_NOT_RUNNING;
  if (!s->waited)
    return XR_ERROR_CALL_ORDER_INVALID;

  bool discarded = s->begun;
  s->waited = false;
  s->begun = true;
  return discarded ? XR_FRAME_DISCARDED : XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEndFrame(XrSession session, const XrFrameEndInfo* info) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  Session* s = fromXrHandle<Session>(session);
  if (!s || !g_instance || g_instance->session != s || !info)
    return XR_ERROR_HANDLE_INVALID;
  if (XrResult lost = lostResult(s); lost != XR_SUCCESS)
    return lost;
  if (!s->running)
    return XR_ERROR_SESSION_NOT_RUNNING;
  if (!s->begun)
    return XR_ERROR_CALL_ORDER_INVALID;

  s->begun = false;
  if (info->environmentBlendMode != XR_ENVIRONMENT_BLEND_MODE_OPAQUE)
    return XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED;

  freeRetired(s, false);

  if (info->layerCount > activeSettings().layers) {
    if (!s->refused)
      logLine("frame refused: %u layers, limit is %u", info->layerCount, activeSettings().layers);
    s->refused += 1;
    return XR_ERROR_LAYER_LIMIT_EXCEEDED;
  }

  bool projection = false;
  const XrCompositionLayerProjection* firstProjection = nullptr;
  const XrCompositionLayerQuad* firstQuad = nullptr;
  for (uint32_t i = 0; i < info->layerCount; ++i) {
    const XrCompositionLayerBaseHeader* layer = info->layers[i];
    if (!layer)
      return XR_ERROR_LAYER_INVALID;

    if (layer->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
      auto* p = reinterpret_cast<const XrCompositionLayerProjection*>(layer);
      if (p->viewCount != 2 || !p->views)
        return XR_ERROR_VALIDATION_FAILURE;
      if (!liveSpace(p->space))
        return XR_ERROR_HANDLE_INVALID;
      for (uint32_t v = 0; v < p->viewCount; ++v) {
        Swapchain* chain = liveSwapchain(p->views[v].subImage.swapchain);
        if (!chain)
          return XR_ERROR_HANDLE_INVALID;
        if (!chain->released)
          return XR_ERROR_LAYER_INVALID;
        for (auto* next = static_cast<const XrBaseInStructure*>(p->views[v].next); next; next = next->next) {
          if (next->type == XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR) {
            if (!g_instance->compositionLayerDepthEnabled)
              return XR_ERROR_LAYER_INVALID;
            auto* depth = reinterpret_cast<const XrCompositionLayerDepthInfoKHR*>(next);
            Swapchain* depthChain = liveSwapchain(depth->subImage.swapchain);
            if (!depthChain)
              return XR_ERROR_HANDLE_INVALID;
            if (!depthChain->released || depth->minDepth > depth->maxDepth ||
                depth->nearZ <= 0.0f || depth->farZ <= 0.0f) {
              return XR_ERROR_LAYER_INVALID;
            }
          }
        }
      }
      if (!firstProjection) firstProjection = p;
      projection = true;
    } else if (layer->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
      auto* q = reinterpret_cast<const XrCompositionLayerQuad*>(layer);
      Swapchain* chain = liveSwapchain(q->subImage.swapchain);
      if (!chain || !liveSpace(q->space))
        return XR_ERROR_HANDLE_INVALID;
      if (!chain->released)
        return XR_ERROR_LAYER_INVALID;
      if (!firstQuad) firstQuad = q;
    } else {
      return XR_ERROR_LAYER_INVALID;
    }
  }

  if (!s->framesTotal)
    logLine("first frame: %u layers%s", info->layerCount, projection ? "" : " (no eyes)");

  s->frames += 1;
  s->framesTotal += 1;
  s->layerSum += info->layerCount;
  s->layerMax = std::max(s->layerMax, info->layerCount);
  s->noProjection += projection ? 0 : 1;

  controlPoll();
  const Settings& cfg = activeSettings();
  std::string capturePrefix;
  bool shouldCapture = controlPopCaptureRequest(capturePrefix);
  if (!shouldCapture && !cfg.captureDir.empty() && cfg.captureEvery > 0 &&
      (s->framesTotal % cfg.captureEvery) == 0) {
    capturePrefix = "auto";
    shouldCapture = true;
  }
  if (shouldCapture && !cfg.captureDir.empty() && s->backend) {
    auto saveSwapchain = [&](Swapchain* chain, uint32_t arrayIndex, const char* suffix) {
      if (!chain || chain->lastReleasedIndex >= chain->images.size()) return;
      ReadbackImage rb;
      if (s->backend->readbackSwapchainImage(chain->images[chain->lastReleasedIndex],
              arrayIndex, chain->width, chain->height, chain->format, rb)) {
        char fname[512];
        std::snprintf(fname, sizeof(fname), "%s\\%s_f%06llu_%s.png",
            cfg.captureDir.c_str(), capturePrefix.c_str(),
            static_cast<unsigned long long>(s->framesTotal), suffix);
        if (writePngFile(fname, rb.width, rb.height, rb.rgba.data(), rb.rowPitch)) {
          logLine("captured %s (%ux%u)", fname, rb.width, rb.height);
        }
      }
    };
    if (firstProjection) {
      for (uint32_t v = 0; v < 2; ++v) {
        Swapchain* chain = liveSwapchain(firstProjection->views[v].subImage.swapchain);
        saveSwapchain(chain, firstProjection->views[v].subImage.imageArrayIndex,
            v == 0 ? "eye0" : "eye1");
      }
    } else if (firstQuad) {
      Swapchain* chain = liveSwapchain(firstQuad->subImage.swapchain);
      saveSwapchain(chain, firstQuad->subImage.imageArrayIndex, "quad");
    }
  }

  logWindow(s, nowNs());
  return XR_SUCCESS;
}

// ---------------------------------------------------------------- entry points

struct Entry {
  const char* name;
  PFN_xrVoidFunction function;
};

#define OXR_ENTRY(f) { #f, reinterpret_cast<PFN_xrVoidFunction>(f) }

const Entry kEntries[] = {
  OXR_ENTRY(xrGetInstanceProcAddr),
  OXR_ENTRY(xrEnumerateApiLayerProperties),
  OXR_ENTRY(xrEnumerateInstanceExtensionProperties),
  OXR_ENTRY(xrCreateInstance),
  OXR_ENTRY(xrDestroyInstance),
  OXR_ENTRY(xrGetInstanceProperties),
  OXR_ENTRY(xrResultToString),
  OXR_ENTRY(xrStructureTypeToString),
  OXR_ENTRY(xrPollEvent),
  OXR_ENTRY(xrStringToPath),
  OXR_ENTRY(xrPathToString),
  OXR_ENTRY(xrGetSystem),
  OXR_ENTRY(xrGetSystemProperties),
  OXR_ENTRY(xrEnumerateViewConfigurations),
  OXR_ENTRY(xrGetViewConfigurationProperties),
  OXR_ENTRY(xrEnumerateViewConfigurationViews),
  OXR_ENTRY(xrEnumerateEnvironmentBlendModes),
  OXR_ENTRY(xrGetD3D12GraphicsRequirementsKHR),
  OXR_ENTRY(xrGetD3D11GraphicsRequirementsKHR),
  OXR_ENTRY(xrGetVulkanGraphicsRequirementsKHR),
  OXR_ENTRY(xrGetVulkanInstanceExtensionsKHR),
  OXR_ENTRY(xrGetVulkanDeviceExtensionsKHR),
  OXR_ENTRY(xrGetVulkanGraphicsDeviceKHR),
  OXR_ENTRY(xrCreateVulkanInstanceKHR),
  OXR_ENTRY(xrCreateVulkanDeviceKHR),
  OXR_ENTRY(xrGetVulkanGraphicsDevice2KHR),
  OXR_ENTRY(xrGetVulkanGraphicsRequirements2KHR),
  OXR_ENTRY(xrGetVisibilityMaskKHR),
  OXR_ENTRY(xrConvertWin32PerformanceCounterToTimeKHR),
  OXR_ENTRY(xrConvertTimeToWin32PerformanceCounterKHR),
  OXR_ENTRY(xrCreateSession),
  OXR_ENTRY(xrDestroySession),
  OXR_ENTRY(xrBeginSession),
  OXR_ENTRY(xrEndSession),
  OXR_ENTRY(xrRequestExitSession),
  OXR_ENTRY(xrEnumerateReferenceSpaces),
  OXR_ENTRY(xrGetReferenceSpaceBoundsRect),
  OXR_ENTRY(xrCreateReferenceSpace),
  OXR_ENTRY(xrCreateActionSpace),
  OXR_ENTRY(xrDestroySpace),
  OXR_ENTRY(xrLocateSpace),
  OXR_ENTRY(xrLocateViews),
  OXR_ENTRY(xrCreateActionSet),
  OXR_ENTRY(xrDestroyActionSet),
  OXR_ENTRY(xrCreateAction),
  OXR_ENTRY(xrDestroyAction),
  OXR_ENTRY(xrSuggestInteractionProfileBindings),
  OXR_ENTRY(xrAttachSessionActionSets),
  OXR_ENTRY(xrGetCurrentInteractionProfile),
  OXR_ENTRY(xrSyncActions),
  OXR_ENTRY(xrGetActionStateBoolean),
  OXR_ENTRY(xrGetActionStateFloat),
  OXR_ENTRY(xrGetActionStateVector2f),
  OXR_ENTRY(xrGetActionStatePose),
  OXR_ENTRY(xrApplyHapticFeedback),
  OXR_ENTRY(xrStopHapticFeedback),
  OXR_ENTRY(xrEnumerateSwapchainFormats),
  OXR_ENTRY(xrCreateSwapchain),
  OXR_ENTRY(xrDestroySwapchain),
  OXR_ENTRY(xrEnumerateSwapchainImages),
  OXR_ENTRY(xrAcquireSwapchainImage),
  OXR_ENTRY(xrWaitSwapchainImage),
  OXR_ENTRY(xrReleaseSwapchainImage),
  OXR_ENTRY(xrWaitFrame),
  OXR_ENTRY(xrBeginFrame),
  OXR_ENTRY(xrEndFrame),
};

#undef OXR_ENTRY

XRAPI_ATTR XrResult XRAPI_CALL xrGetInstanceProcAddr(
    XrInstance, const char* name, PFN_xrVoidFunction* function) {
  if (!name || !function)
    return XR_ERROR_VALIDATION_FAILURE;

  for (const Entry& e : kEntries) {
    if (!std::strcmp(e.name, name)) {
      *function = e.function;
      return XR_SUCCESS;
    }
  }

  *function = nullptr;
  return XR_ERROR_FUNCTION_UNSUPPORTED;
}

}  // namespace
}  // namespace oxr_null

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    oxr_null::logLine("loaded into %s", exe);
  }
  return TRUE;
}

extern "C" XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(
    const XrNegotiateLoaderInfo* loaderInfo, XrNegotiateRuntimeRequest* request) {
  if (!loaderInfo || !request ||
      loaderInfo->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO ||
      loaderInfo->structVersion != XR_LOADER_INFO_STRUCT_VERSION ||
      loaderInfo->structSize != sizeof(XrNegotiateLoaderInfo) ||
      request->structType != XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST ||
      request->structVersion != XR_RUNTIME_INFO_STRUCT_VERSION ||
      request->structSize != sizeof(XrNegotiateRuntimeRequest) ||
      loaderInfo->minInterfaceVersion > XR_CURRENT_LOADER_RUNTIME_VERSION ||
      loaderInfo->maxInterfaceVersion < XR_CURRENT_LOADER_RUNTIME_VERSION) {
    return XR_ERROR_INITIALIZATION_FAILED;
  }

  request->runtimeInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
  request->runtimeApiVersion = std::min<XrVersion>(XR_API_VERSION_1_0, loaderInfo->maxApiVersion);
  request->getInstanceProcAddr = oxr_null::xrGetInstanceProcAddr;
  oxr_null::logLine("loaded by the OpenXR loader");
  return XR_SUCCESS;
}
