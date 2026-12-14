#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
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

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void require(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

template <typename Fn>
Fn getProc(PFN_xrGetInstanceProcAddr gipa, XrInstance inst, const char* name) {
  PFN_xrVoidFunction fn = nullptr;
  XrResult r = gipa(inst, name, &fn);
  require(XR_SUCCEEDED(r) && fn != nullptr, name);
  return reinterpret_cast<Fn>(fn);
}

bool createTestD3D12Device(ID3D12Device** outDevice, ID3D12CommandQueue** outQueue) {
  *outDevice = nullptr;
  *outQueue = nullptr;
  if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0,
          __uuidof(ID3D12Device), reinterpret_cast<void**>(outDevice)))) {
    IDXGIFactory4* factory = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(&factory)))) {
      IDXGIAdapter* warp = nullptr;
      if (SUCCEEDED(factory->EnumWarpAdapter(__uuidof(IDXGIAdapter), reinterpret_cast<void**>(&warp)))) {
        D3D12CreateDevice(warp, D3D_FEATURE_LEVEL_11_0,
            __uuidof(ID3D12Device), reinterpret_cast<void**>(outDevice));
        warp->Release();
      }
      factory->Release();
    }
  }
  if (!*outDevice) return false;
  D3D12_COMMAND_QUEUE_DESC qd{};
  qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  if (FAILED((*outDevice)->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue),
          reinterpret_cast<void**>(outQueue)))) {
    (*outDevice)->Release();
    *outDevice = nullptr;
    return false;
  }
  return true;
}

bool createTestD3D11Device(ID3D11Device** outDevice) {
  *outDevice = nullptr;
  D3D_FEATURE_LEVEL fl{};
  if (SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
          nullptr, 0, D3D11_SDK_VERSION, outDevice, &fl, nullptr))) {
    return true;
  }
  return SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
      nullptr, 0, D3D11_SDK_VERSION, outDevice, &fl, nullptr));
}

}  // namespace

int main(int argc, char** argv) {
  const char* dllPath = argc > 1 ? argv[1] : "openxr_null_runtime.dll";
  HMODULE mod = LoadLibraryA(dllPath);
  require(mod != nullptr, "LoadLibrary(openxr_null_runtime.dll)");
  if (!mod) return 1;

  auto negotiate = reinterpret_cast<PFN_xrNegotiateLoaderRuntimeInterface>(
      GetProcAddress(mod, "xrNegotiateLoaderRuntimeInterface"));
  require(negotiate != nullptr, "xrNegotiateLoaderRuntimeInterface exported");
  if (!negotiate) return 1;

  XrNegotiateLoaderInfo loaderInfo{};
  loaderInfo.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
  loaderInfo.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
  loaderInfo.structSize = sizeof(loaderInfo);
  loaderInfo.minInterfaceVersion = 1;
  loaderInfo.maxInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
  loaderInfo.minApiVersion = XR_API_VERSION_1_0;
  loaderInfo.maxApiVersion = XR_API_VERSION_1_0;

  XrNegotiateRuntimeRequest request{};
  request.structType = XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST;
  request.structVersion = XR_RUNTIME_INFO_STRUCT_VERSION;
  request.structSize = sizeof(request);

  require(negotiate(&loaderInfo, &request) == XR_SUCCESS, "loader negotiation succeeds");
  PFN_xrGetInstanceProcAddr gipa = request.getInstanceProcAddr;
  require(gipa != nullptr, "getInstanceProcAddr returned");

  auto pEnumExts = getProc<PFN_xrEnumerateInstanceExtensionProperties>(gipa, XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties");
  auto pCreateInstance = getProc<PFN_xrCreateInstance>(gipa, XR_NULL_HANDLE, "xrCreateInstance");
  auto pDestroyInstance = getProc<PFN_xrDestroyInstance>(gipa, XR_NULL_HANDLE, "xrDestroyInstance");
  auto pGetSystem = getProc<PFN_xrGetSystem>(gipa, XR_NULL_HANDLE, "xrGetSystem");
  auto pGetSystemProps = getProc<PFN_xrGetSystemProperties>(gipa, XR_NULL_HANDLE, "xrGetSystemProperties");
  auto pEnumViews = getProc<PFN_xrEnumerateViewConfigurationViews>(gipa, XR_NULL_HANDLE, "xrEnumerateViewConfigurationViews");
  auto pCreateSession = getProc<PFN_xrCreateSession>(gipa, XR_NULL_HANDLE, "xrCreateSession");
  auto pDestroySession = getProc<PFN_xrDestroySession>(gipa, XR_NULL_HANDLE, "xrDestroySession");
  auto pBeginSession = getProc<PFN_xrBeginSession>(gipa, XR_NULL_HANDLE, "xrBeginSession");
  auto pEndSession = getProc<PFN_xrEndSession>(gipa, XR_NULL_HANDLE, "xrEndSession");
  auto pPollEvent = getProc<PFN_xrPollEvent>(gipa, XR_NULL_HANDLE, "xrPollEvent");
  auto pCreateRefSpace = getProc<PFN_xrCreateReferenceSpace>(gipa, XR_NULL_HANDLE, "xrCreateReferenceSpace");
  auto pDestroySpace = getProc<PFN_xrDestroySpace>(gipa, XR_NULL_HANDLE, "xrDestroySpace");
  auto pLocateViews = getProc<PFN_xrLocateViews>(gipa, XR_NULL_HANDLE, "xrLocateViews");
  auto pCreateActionSet = getProc<PFN_xrCreateActionSet>(gipa, XR_NULL_HANDLE, "xrCreateActionSet");
  auto pCreateAction = getProc<PFN_xrCreateAction>(gipa, XR_NULL_HANDLE, "xrCreateAction");
  auto pAttachActionSets = getProc<PFN_xrAttachSessionActionSets>(gipa, XR_NULL_HANDLE, "xrAttachSessionActionSets");
  auto pSyncActions = getProc<PFN_xrSyncActions>(gipa, XR_NULL_HANDLE, "xrSyncActions");
  auto pGetBool = getProc<PFN_xrGetActionStateBoolean>(gipa, XR_NULL_HANDLE, "xrGetActionStateBoolean");
  auto pGetFloat = getProc<PFN_xrGetActionStateFloat>(gipa, XR_NULL_HANDLE, "xrGetActionStateFloat");
  auto pGetVec2 = getProc<PFN_xrGetActionStateVector2f>(gipa, XR_NULL_HANDLE, "xrGetActionStateVector2f");
  auto pEnumFormats = getProc<PFN_xrEnumerateSwapchainFormats>(gipa, XR_NULL_HANDLE, "xrEnumerateSwapchainFormats");
  auto pCreateSwapchain = getProc<PFN_xrCreateSwapchain>(gipa, XR_NULL_HANDLE, "xrCreateSwapchain");
  auto pDestroySwapchain = getProc<PFN_xrDestroySwapchain>(gipa, XR_NULL_HANDLE, "xrDestroySwapchain");
  auto pEnumImages = getProc<PFN_xrEnumerateSwapchainImages>(gipa, XR_NULL_HANDLE, "xrEnumerateSwapchainImages");
  auto pAcquire = getProc<PFN_xrAcquireSwapchainImage>(gipa, XR_NULL_HANDLE, "xrAcquireSwapchainImage");
  auto pWaitImg = getProc<PFN_xrWaitSwapchainImage>(gipa, XR_NULL_HANDLE, "xrWaitSwapchainImage");
  auto pRelease = getProc<PFN_xrReleaseSwapchainImage>(gipa, XR_NULL_HANDLE, "xrReleaseSwapchainImage");
  auto pWaitFrame = getProc<PFN_xrWaitFrame>(gipa, XR_NULL_HANDLE, "xrWaitFrame");
  auto pBeginFrame = getProc<PFN_xrBeginFrame>(gipa, XR_NULL_HANDLE, "xrBeginFrame");
  auto pEndFrame = getProc<PFN_xrEndFrame>(gipa, XR_NULL_HANDLE, "xrEndFrame");

  // 1. Advertised extensions
  uint32_t extCount = 0;
  require(pEnumExts(nullptr, 0, &extCount, nullptr) == XR_SUCCESS && extCount == 8,
      "eight extensions advertised");
  std::vector<XrExtensionProperties> exts(extCount, XrExtensionProperties{ XR_TYPE_EXTENSION_PROPERTIES });
  require(pEnumExts(nullptr, extCount, &extCount, exts.data()) == XR_SUCCESS, "enumerate extensions");

  // 2. Configure asymmetric FOV, custom IPD, custom size, unpaced rate
  SetEnvironmentVariableA("OXR_NULL_SIZE", "1920x1800");
  SetEnvironmentVariableA("OXR_NULL_RATE", "0");
  SetEnvironmentVariableA("OXR_NULL_LAYERS", "4");
  SetEnvironmentVariableA("OXR_NULL_IPD", "68");
  SetEnvironmentVariableA("OXR_NULL_FOV", "-54,44,48,-50,-44,54,48,-50");
  SetEnvironmentVariableA("OXR_NULL_SYSTEM_NAME", "Test Virtual HMD");

  const char* enabledExts[] = {
    XR_KHR_D3D12_ENABLE_EXTENSION_NAME,
    XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME,
    XR_KHR_VISIBILITY_MASK_EXTENSION_NAME,
    XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME,
  };
  XrInstanceCreateInfo ici{ XR_TYPE_INSTANCE_CREATE_INFO };
  std::strcpy(ici.applicationInfo.applicationName, "null_runtime_tests");
  ici.applicationInfo.apiVersion = XR_API_VERSION_1_0;
  ici.enabledExtensionCount = 4;
  ici.enabledExtensionNames = enabledExts;

  XrInstance instance = XR_NULL_HANDLE;
  require(pCreateInstance(&ici, &instance) == XR_SUCCESS, "create D3D12 instance");

  auto pGetD3D12Reqs = getProc<PFN_xrGetD3D12GraphicsRequirementsKHR>(gipa, instance, "xrGetD3D12GraphicsRequirementsKHR");
  auto pGetVisMask = getProc<PFN_xrGetVisibilityMaskKHR>(gipa, instance, "xrGetVisibilityMaskKHR");
  auto pQpcToTime = getProc<PFN_xrConvertWin32PerformanceCounterToTimeKHR>(gipa, instance, "xrConvertWin32PerformanceCounterToTimeKHR");
  auto pTimeToQpc = getProc<PFN_xrConvertTimeToWin32PerformanceCounterKHR>(gipa, instance, "xrConvertTimeToWin32PerformanceCounterKHR");

  // Win32 QPC time conversion round-trip
  LARGE_INTEGER qpcNow{}, qpcBack{};
  QueryPerformanceCounter(&qpcNow);
  XrTime xrTime = 0;
  require(pQpcToTime(instance, &qpcNow, &xrTime) == XR_SUCCESS && xrTime > 0, "QPC to XrTime");
  require(pTimeToQpc(instance, xrTime, &qpcBack) == XR_SUCCESS &&
      std::llabs(qpcBack.QuadPart - qpcNow.QuadPart) <= 2, "XrTime to QPC round-trip");

  XrSystemGetInfo sgi{ XR_TYPE_SYSTEM_GET_INFO };
  sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
  XrSystemId systemId = XR_NULL_SYSTEM_ID;
  require(pGetSystem(instance, &sgi, &systemId) == XR_SUCCESS, "get HMD system");

  XrSystemProperties sysProps{ XR_TYPE_SYSTEM_PROPERTIES };
  require(pGetSystemProps(instance, systemId, &sysProps) == XR_SUCCESS, "get system properties");
  require(std::strcmp(sysProps.systemName, "Test Virtual HMD") == 0, "custom system name applied");
  require(sysProps.graphicsProperties.maxLayerCount == 4, "custom maxLayerCount applied");

  uint32_t viewCount = 0;
  XrViewConfigurationView cfgViews[2] = {
    { XR_TYPE_VIEW_CONFIGURATION_VIEW }, { XR_TYPE_VIEW_CONFIGURATION_VIEW }
  };
  require(pEnumViews(instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
      2, &viewCount, cfgViews) == XR_SUCCESS && viewCount == 2, "enumerate 2 stereo views");
  require(cfgViews[0].recommendedImageRectWidth == 1920 && cfgViews[0].recommendedImageRectHeight == 1800,
      "custom eye size applied");

  XrGraphicsRequirementsD3D12KHR d3d12Reqs{ XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR };
  require(pGetD3D12Reqs(instance, systemId, &d3d12Reqs) == XR_SUCCESS, "D3D12 graphics requirements");

  // 3. Real D3D12 session, stereo-array swapchain, views, visibility mask, frame loop
  ID3D12Device* d3d12Device = nullptr;
  ID3D12CommandQueue* d3d12Queue = nullptr;
  if (createTestD3D12Device(&d3d12Device, &d3d12Queue)) {
    XrGraphicsBindingD3D12KHR binding{ XR_TYPE_GRAPHICS_BINDING_D3D12_KHR };
    binding.device = d3d12Device;
    binding.queue = d3d12Queue;

    XrSessionCreateInfo sci{ XR_TYPE_SESSION_CREATE_INFO };
    sci.next = &binding;
    sci.systemId = systemId;
    XrSession session = XR_NULL_HANDLE;
    require(pCreateSession(instance, &sci, &session) == XR_SUCCESS, "create D3D12 session");

    XrVisibilityMaskKHR mask{ XR_TYPE_VISIBILITY_MASK_KHR };
    require(pGetVisMask(session, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0,
        XR_VISIBILITY_MASK_TYPE_HIDDEN_TRIANGLE_MESH_KHR, &mask) == XR_SUCCESS &&
        mask.vertexCountOutput == 0 && mask.indexCountOutput == 0, "visibility mask returns empty mesh");

    uint32_t fmtCount = 0;
    require(pEnumFormats(session, 0, &fmtCount, nullptr) == XR_SUCCESS && fmtCount >= 4, "D3D12 formats");

    XrReferenceSpaceCreateInfo rsci{ XR_TYPE_REFERENCE_SPACE_CREATE_INFO };
    rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    rsci.poseInReferenceSpace.orientation.w = 1.0f;
    XrSpace localSpace = XR_NULL_HANDLE;
    require(pCreateRefSpace(session, &rsci, &localSpace) == XR_SUCCESS, "create LOCAL space");

    XrSwapchainCreateInfo swci{ XR_TYPE_SWAPCHAIN_CREATE_INFO };
    swci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    swci.format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    swci.sampleCount = 1;
    swci.width = 512;
    swci.height = 512;
    swci.faceCount = 1;
    swci.arraySize = 2;
    swci.mipCount = 1;
    XrSwapchain swapchain = XR_NULL_HANDLE;
    require(pCreateSwapchain(session, &swci, &swapchain) == XR_SUCCESS, "create D3D12 stereo-array swapchain");

    uint32_t imgCount = 0;
    require(pEnumImages(swapchain, 0, &imgCount, nullptr) == XR_SUCCESS && imgCount == 3, "3 swapchain images");
    XrSwapchainImageD3D12KHR imgs[3] = {
      { XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR },
      { XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR },
      { XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR },
    };
    require(pEnumImages(swapchain, 3, &imgCount, reinterpret_cast<XrSwapchainImageBaseHeader*>(imgs)) == XR_SUCCESS &&
        imgs[0].texture != nullptr && imgs[1].texture != nullptr && imgs[2].texture != nullptr,
        "D3D12 swapchain textures populated");

    XrSessionBeginInfo sbi{ XR_TYPE_SESSION_BEGIN_INFO };
    sbi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    require(pBeginSession(session, &sbi) == XR_SUCCESS, "begin D3D12 session");

    XrFrameWaitInfo fwi{ XR_TYPE_FRAME_WAIT_INFO };
    XrFrameState fs{ XR_TYPE_FRAME_STATE };
    require(pWaitFrame(session, &fwi, &fs) == XR_SUCCESS && fs.shouldRender == XR_TRUE, "waitFrame");

    XrFrameBeginInfo fbi{ XR_TYPE_FRAME_BEGIN_INFO };
    require(pBeginFrame(session, &fbi) == XR_SUCCESS, "beginFrame");

    // Verify asymmetric FOV and 68 mm IPD
    XrViewLocateInfo vli{ XR_TYPE_VIEW_LOCATE_INFO };
    vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    vli.displayTime = fs.predictedDisplayTime;
    vli.space = localSpace;
    XrViewState vs{ XR_TYPE_VIEW_STATE };
    XrView views[2] = { { XR_TYPE_VIEW }, { XR_TYPE_VIEW } };
    uint32_t located = 0;
    require(pLocateViews(session, &vli, &vs, 2, &located, views) == XR_SUCCESS && located == 2, "locateViews");
    require(std::fabs((views[1].pose.position.x - views[0].pose.position.x) - 0.068f) < 1e-4f,
        "custom IPD reflected in eye separation");
    require(views[0].fov.angleLeft < -0.90f && views[1].fov.angleRight > 0.90f,
        "asymmetric FOV applied per eye");

    // Submitting before releasing swapchain must fail
    XrCompositionLayerProjectionView projViews[2] = {
      { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW },
      { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW },
    };
    for (int e = 0; e < 2; ++e) {
      projViews[e].pose = views[e].pose;
      projViews[e].fov = views[e].fov;
      projViews[e].subImage.swapchain = swapchain;
      projViews[e].subImage.imageRect = { { 0, 0 }, { 512, 512 } };
      projViews[e].subImage.imageArrayIndex = e;
    }
    XrCompositionLayerProjection proj{ XR_TYPE_COMPOSITION_LAYER_PROJECTION };
    proj.space = localSpace;
    proj.viewCount = 2;
    proj.views = projViews;
    const XrCompositionLayerBaseHeader* layerPtr = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&proj);
    XrFrameEndInfo fei{ XR_TYPE_FRAME_END_INFO };
    fei.displayTime = fs.predictedDisplayTime;
    fei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    fei.layerCount = 1;
    fei.layers = &layerPtr;
    require(pEndFrame(session, &fei) == XR_ERROR_LAYER_INVALID, "unreleased swapchain rejected");

    // Acquire, wait, release, then endFrame succeeds
    uint32_t idx = 99;
    XrSwapchainImageAcquireInfo ai{ XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
    XrSwapchainImageWaitInfo wi{ XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
    wi.timeout = XR_INFINITE_DURATION;
    XrSwapchainImageReleaseInfo ri{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
    require(pAcquire(swapchain, &ai, &idx) == XR_SUCCESS && idx == 0, "acquire swapchain image");
    require(pWaitImg(swapchain, &wi) == XR_SUCCESS, "wait swapchain image");
    require(pRelease(swapchain, &ri) == XR_SUCCESS, "release swapchain image");

    require(pWaitFrame(session, &fwi, &fs) == XR_SUCCESS, "waitFrame 2");
    require(pBeginFrame(session, &fbi) == XR_SUCCESS, "beginFrame 2");
    fei.displayTime = fs.predictedDisplayTime;
    require(pEndFrame(session, &fei) == XR_SUCCESS, "endFrame succeeds after release");

    // Depth composition layer validation (XR_KHR_composition_layer_depth)
    XrSwapchainCreateInfo dswci = swci;
    dswci.usageFlags = XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    dswci.format = DXGI_FORMAT_D32_FLOAT;
    XrSwapchain depthSwapchain = XR_NULL_HANDLE;
    require(pCreateSwapchain(session, &dswci, &depthSwapchain) == XR_SUCCESS, "create D3D12 depth swapchain");

    XrCompositionLayerDepthInfoKHR depthInfo[2] = {
      { XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR },
      { XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR },
    };
    for (int e = 0; e < 2; ++e) {
      depthInfo[e].subImage.swapchain = depthSwapchain;
      depthInfo[e].subImage.imageRect = { { 0, 0 }, { 512, 512 } };
      depthInfo[e].subImage.imageArrayIndex = e;
      depthInfo[e].minDepth = 0.0f;
      depthInfo[e].maxDepth = 1.0f;
      depthInfo[e].nearZ = 0.1f;
      depthInfo[e].farZ = 100.0f;
      projViews[e].next = &depthInfo[e];
    }

    require(pWaitFrame(session, &fwi, &fs) == XR_SUCCESS, "waitFrame depth unreleased");
    require(pBeginFrame(session, &fbi) == XR_SUCCESS, "beginFrame depth unreleased");
    fei.displayTime = fs.predictedDisplayTime;
    require(pEndFrame(session, &fei) == XR_ERROR_LAYER_INVALID, "unreleased depth swapchain rejected");

    require(pAcquire(depthSwapchain, &ai, &idx) == XR_SUCCESS, "acquire depth image");
    require(pWaitImg(depthSwapchain, &wi) == XR_SUCCESS, "wait depth image");
    require(pRelease(depthSwapchain, &ri) == XR_SUCCESS, "release depth image");

    require(pWaitFrame(session, &fwi, &fs) == XR_SUCCESS, "waitFrame depth released");
    require(pBeginFrame(session, &fbi) == XR_SUCCESS, "beginFrame depth released");
    fei.displayTime = fs.predictedDisplayTime;
    require(pEndFrame(session, &fei) == XR_SUCCESS, "endFrame with depth layer succeeds");

    projViews[0].next = nullptr;
    projViews[1].next = nullptr;
    require(pDestroySwapchain(depthSwapchain) == XR_SUCCESS, "destroy depth swapchain");

    // Layer limit enforcement (configured to 4)
    const XrCompositionLayerBaseHeader* tooMany[5] = { layerPtr, layerPtr, layerPtr, layerPtr, layerPtr };
    require(pWaitFrame(session, &fwi, &fs) == XR_SUCCESS, "waitFrame 3");
    require(pBeginFrame(session, &fbi) == XR_SUCCESS, "beginFrame 3");
    fei.layerCount = 5;
    fei.layers = tooMany;
    require(pEndFrame(session, &fei) == XR_ERROR_LAYER_LIMIT_EXCEEDED, "layer limit enforced");

    require(pDestroySwapchain(swapchain) == XR_SUCCESS, "destroy swapchain");
    require(pDestroySwapchain(swapchain) == XR_ERROR_HANDLE_INVALID, "double destroy rejected");
    require(pDestroySpace(localSpace) == XR_SUCCESS, "destroy space");
    require(pEndSession(session) == XR_SUCCESS, "end D3D12 session");
    require(pDestroySession(session) == XR_SUCCESS, "destroy D3D12 session");

    d3d12Queue->Release();
    d3d12Device->Release();
  }

  require(pDestroyInstance(instance) == XR_SUCCESS, "destroy D3D12 instance");

  // 4. D3D11 session & swapchain test + OXR_NULL_AWAY session loss
  char tempDir[MAX_PATH] = {};
  GetTempPathA(MAX_PATH, tempDir);
  std::string awayFile = std::string(tempDir) + "oxr_null_test_away.txt";
  DeleteFileA(awayFile.c_str());
  SetEnvironmentVariableA("OXR_NULL_AWAY", awayFile.c_str());

  const char* d3d11Ext[] = { XR_KHR_D3D11_ENABLE_EXTENSION_NAME };
  ici.enabledExtensionCount = 1;
  ici.enabledExtensionNames = d3d11Ext;
  require(pCreateInstance(&ici, &instance) == XR_SUCCESS, "create D3D11 instance");

  auto pGetD3D11Reqs = getProc<PFN_xrGetD3D11GraphicsRequirementsKHR>(gipa, instance, "xrGetD3D11GraphicsRequirementsKHR");
  XrGraphicsRequirementsD3D11KHR d3d11Reqs{ XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR };
  require(pGetD3D11Reqs(instance, systemId, &d3d11Reqs) == XR_SUCCESS, "D3D11 graphics requirements");

  ID3D11Device* d3d11Device = nullptr;
  if (createTestD3D11Device(&d3d11Device)) {
    XrGraphicsBindingD3D11KHR binding{ XR_TYPE_GRAPHICS_BINDING_D3D11_KHR };
    binding.device = d3d11Device;
    XrSessionCreateInfo sci{ XR_TYPE_SESSION_CREATE_INFO };
    sci.next = &binding;
    sci.systemId = systemId;
    XrSession session = XR_NULL_HANDLE;
    require(pCreateSession(instance, &sci, &session) == XR_SUCCESS, "create D3D11 session");

    XrSwapchainCreateInfo swci{ XR_TYPE_SWAPCHAIN_CREATE_INFO };
    swci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    swci.format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    swci.sampleCount = 1;
    swci.width = 256;
    swci.height = 256;
    swci.faceCount = 1;
    swci.arraySize = 1;
    swci.mipCount = 1;
    XrSwapchain sw = XR_NULL_HANDLE;
    require(pCreateSwapchain(session, &swci, &sw) == XR_SUCCESS, "create D3D11 swapchain");

    XrSwapchainImageD3D11KHR imgs[3] = {
      { XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR },
      { XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR },
      { XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR },
    };
    uint32_t imgCount = 0;
    require(pEnumImages(sw, 3, &imgCount, reinterpret_cast<XrSwapchainImageBaseHeader*>(imgs)) == XR_SUCCESS &&
        imgCount == 3 && imgs[0].texture != nullptr, "D3D11 textures populated");

    // Trigger session loss via away file
    Sleep(120);
    FILE* f = std::fopen(awayFile.c_str(), "w");
    if (f) { std::fputs("session\n", f); std::fclose(f); }
    XrSessionBeginInfo sbi{ XR_TYPE_SESSION_BEGIN_INFO };
    sbi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    require(pBeginSession(session, &sbi) == XR_ERROR_SESSION_LOST, "OXR_NULL_AWAY triggers session loss");

    // Drain events and check LOSS_PENDING was queued
    bool sawLossPending = false;
    XrEventDataBuffer ev{ XR_TYPE_EVENT_DATA_BUFFER };
    while (pPollEvent(instance, &ev) == XR_SUCCESS) {
      if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED &&
          reinterpret_cast<const XrEventDataSessionStateChanged&>(ev).state == XR_SESSION_STATE_LOSS_PENDING) {
        sawLossPending = true;
      }
    }
    require(sawLossPending, "XR_SESSION_STATE_LOSS_PENDING event delivered");

    DeleteFileA(awayFile.c_str());
    require(pDestroySession(session) == XR_SUCCESS, "destroy D3D11 session");
    d3d11Device->Release();
  }

  require(pDestroyInstance(instance) == XR_SUCCESS, "destroy D3D11 instance");

  // 5. XR_MND_headless + XR_KHR_vulkan_enable2 test (no graphics binding needed)
  SetEnvironmentVariableA("OXR_NULL_AWAY", nullptr);
  const char* headlessExts[] = {
    XR_MND_HEADLESS_EXTENSION_NAME,
    XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME,
  };
  ici.enabledExtensionCount = 2;
  ici.enabledExtensionNames = headlessExts;
  require(pCreateInstance(&ici, &instance) == XR_SUCCESS, "create headless + vulkan2 instance");

  auto pGetVkReqs2 = getProc<PFN_xrGetVulkanGraphicsRequirements2KHR>(
      gipa, instance, "xrGetVulkanGraphicsRequirements2KHR");
  XrGraphicsRequirementsVulkan2KHR vkReqs2{ XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR };
  require(pGetVkReqs2(instance, systemId, &vkReqs2) == XR_SUCCESS, "vulkan_enable2 requirements");

  XrSessionCreateInfo hsci{ XR_TYPE_SESSION_CREATE_INFO };
  hsci.systemId = systemId;
  XrSession hSession = XR_NULL_HANDLE;
  require(pCreateSession(instance, &hsci, &hSession) == XR_SUCCESS, "create MND_headless session");

  XrSessionBeginInfo hsbi{ XR_TYPE_SESSION_BEGIN_INFO };
  hsbi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
  require(pBeginSession(hSession, &hsbi) == XR_SUCCESS, "begin headless session");

  XrFrameWaitInfo hfwi{ XR_TYPE_FRAME_WAIT_INFO };
  XrFrameState hfs{ XR_TYPE_FRAME_STATE };
  XrFrameBeginInfo hfbi{ XR_TYPE_FRAME_BEGIN_INFO };
  XrFrameEndInfo hfei{ XR_TYPE_FRAME_END_INFO };
  hfei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  hfei.layerCount = 0;
  require(pWaitFrame(hSession, &hfwi, &hfs) == XR_SUCCESS, "headless waitFrame");
  require(pBeginFrame(hSession, &hfbi) == XR_SUCCESS, "headless beginFrame");
  hfei.displayTime = hfs.predictedDisplayTime;
  require(pEndFrame(hSession, &hfei) == XR_SUCCESS, "headless endFrame (0 layers)");

  require(pEndSession(hSession) == XR_SUCCESS, "end headless session");
  require(pDestroySession(hSession) == XR_SUCCESS, "destroy headless session");
  require(pDestroyInstance(instance) == XR_SUCCESS, "destroy headless instance");

  // 6. Dynamic input control (file + named pipe) & D3D12 PNG frame readback test
  std::string ctrlFile = std::string(tempDir) + "oxr_null_test_ctrl.txt";
  std::string capDir = std::string(tempDir) + "oxr_null_test_captures";
  std::string pipeName = "\\\\.\\pipe\\oxr_null_test_pipe";
  DeleteFileA(ctrlFile.c_str());
  {
    FILE* cf = std::fopen(ctrlFile.c_str(), "w");
    if (cf) {
      std::fputs("head pos 0.5 1.8 -0.25\n", cf);
      std::fputs("head rot 90 0 0\n", cf);
      std::fputs("action bool fire 1\n", cf);
      std::fputs("action float grip 0.75\n", cf);
      std::fputs("action vec2 stick 0.5 -0.25\n", cf);
      std::fclose(cf);
    }
  }
  SetEnvironmentVariableA("OXR_NULL_CONTROL", ctrlFile.c_str());
  SetEnvironmentVariableA("OXR_NULL_PIPE", pipeName.c_str());
  SetEnvironmentVariableA("OXR_NULL_CAPTURE_DIR", capDir.c_str());
  SetEnvironmentVariableA("OXR_NULL_CAPTURE_EVERY", "0");

  const char* ctrlExts[] = { XR_KHR_D3D12_ENABLE_EXTENSION_NAME };
  ici.enabledExtensionCount = 1;
  ici.enabledExtensionNames = ctrlExts;
  require(pCreateInstance(&ici, &instance) == XR_SUCCESS, "create control+capture D3D12 instance");

  if (createTestD3D12Device(&d3d12Device, &d3d12Queue)) {
    XrGraphicsBindingD3D12KHR binding{ XR_TYPE_GRAPHICS_BINDING_D3D12_KHR };
    binding.device = d3d12Device;
    binding.queue = d3d12Queue;
    XrSessionCreateInfo sci{ XR_TYPE_SESSION_CREATE_INFO };
    sci.next = &binding;
    sci.systemId = systemId;
    XrSession session = XR_NULL_HANDLE;
    require(pCreateSession(instance, &sci, &session) == XR_SUCCESS, "create control D3D12 session");

    XrActionSetCreateInfo asci{ XR_TYPE_ACTION_SET_CREATE_INFO };
    std::strcpy(asci.actionSetName, "gameplay");
    std::strcpy(asci.localizedActionSetName, "Gameplay");
    XrActionSet actSet = XR_NULL_HANDLE;
    require(pCreateActionSet(instance, &asci, &actSet) == XR_SUCCESS, "create action set");

    auto makeAct = [&](const char* name, XrActionType type) {
      XrActionCreateInfo aci{ XR_TYPE_ACTION_CREATE_INFO };
      std::strcpy(aci.actionName, name);
      std::strcpy(aci.localizedActionName, name);
      aci.actionType = type;
      XrAction a = XR_NULL_HANDLE;
      require(pCreateAction(actSet, &aci, &a) == XR_SUCCESS, name);
      return a;
    };
    XrAction aFire = makeAct("fire", XR_ACTION_TYPE_BOOLEAN_INPUT);
    XrAction aGrip = makeAct("grip", XR_ACTION_TYPE_FLOAT_INPUT);
    XrAction aStick = makeAct("stick", XR_ACTION_TYPE_VECTOR2F_INPUT);

    XrSessionActionSetsAttachInfo asai{ XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO };
    asai.countActionSets = 1;
    asai.actionSets = &actSet;
    require(pAttachActionSets(session, &asai) == XR_SUCCESS, "attach action set");

    XrReferenceSpaceCreateInfo stageInfo{ XR_TYPE_REFERENCE_SPACE_CREATE_INFO };
    stageInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
    stageInfo.poseInReferenceSpace.orientation.w = 1.0f;
    XrSpace stageSpace = XR_NULL_HANDLE;
    require(pCreateRefSpace(session, &stageInfo, &stageSpace) == XR_SUCCESS, "create STAGE space");

    XrSwapchainCreateInfo swci{ XR_TYPE_SWAPCHAIN_CREATE_INFO };
    swci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    swci.format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    swci.sampleCount = 1;
    swci.width = 64;
    swci.height = 64;
    swci.faceCount = 1;
    swci.arraySize = 2;
    swci.mipCount = 1;
    XrSwapchain sw = XR_NULL_HANDLE;
    require(pCreateSwapchain(session, &swci, &sw) == XR_SUCCESS, "create 64x64 capture swapchain");

    XrSessionBeginInfo sbi{ XR_TYPE_SESSION_BEGIN_INFO };
    sbi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    require(pBeginSession(session, &sbi) == XR_SUCCESS, "begin control session");

    // Verify control file actions + head pose
    XrActiveActionSet activeSet{ actSet, XR_NULL_PATH };
    XrActionsSyncInfo syncInfo{ XR_TYPE_ACTIONS_SYNC_INFO };
    syncInfo.countActiveActionSets = 1;
    syncInfo.activeActionSets = &activeSet;
    require(pSyncActions(session, &syncInfo) == XR_SUCCESS, "syncActions 1");

    XrActionStateGetInfo gi{ XR_TYPE_ACTION_STATE_GET_INFO };
    XrActionStateBoolean bState{ XR_TYPE_ACTION_STATE_BOOLEAN };
    gi.action = aFire;
    require(pGetBool(session, &gi, &bState) == XR_SUCCESS &&
        bState.currentState == XR_TRUE && bState.changedSinceLastSync == XR_TRUE,
        "bool action controlled via file");

    XrActionStateFloat fState{ XR_TYPE_ACTION_STATE_FLOAT };
    gi.action = aGrip;
    require(pGetFloat(session, &gi, &fState) == XR_SUCCESS &&
        std::fabs(fState.currentState - 0.75f) < 1e-4f, "float action controlled via file");

    XrActionStateVector2f vState{ XR_TYPE_ACTION_STATE_VECTOR2F };
    gi.action = aStick;
    require(pGetVec2(session, &gi, &vState) == XR_SUCCESS &&
        std::fabs(vState.currentState.x - 0.5f) < 1e-4f &&
        std::fabs(vState.currentState.y + 0.25f) < 1e-4f, "vec2 action controlled via file");

    // Second sync without change clears changedSinceLastSync
    require(pSyncActions(session, &syncInfo) == XR_SUCCESS, "syncActions 2");
    gi.action = aFire;
    require(pGetBool(session, &gi, &bState) == XR_SUCCESS &&
        bState.currentState == XR_TRUE && bState.changedSinceLastSync == XR_FALSE,
        "changedSinceLastSync clears on next sync");

    // Send head pose + capture command over Named Pipe
    Sleep(50);
    HANDLE hPipe = CreateFileA(pipeName.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    require(hPipe != INVALID_HANDLE_VALUE, "connect to control named pipe");
    if (hPipe != INVALID_HANDLE_VALUE) {
      const char* msg = "head pos 1.25 1.90 -0.50\ncapture pipe_shot\n";
      DWORD written = 0;
      WriteFile(hPipe, msg, static_cast<DWORD>(std::strlen(msg)), &written, nullptr);
      FlushFileBuffers(hPipe);
      CloseHandle(hPipe);
      Sleep(50);
    }

    XrFrameWaitInfo fwi{ XR_TYPE_FRAME_WAIT_INFO };
    XrFrameState fs{ XR_TYPE_FRAME_STATE };
    XrFrameBeginInfo fbi{ XR_TYPE_FRAME_BEGIN_INFO };
    require(pWaitFrame(session, &fwi, &fs) == XR_SUCCESS, "capture waitFrame");
    require(pBeginFrame(session, &fbi) == XR_SUCCESS, "capture beginFrame");

    XrViewLocateInfo vli{ XR_TYPE_VIEW_LOCATE_INFO };
    vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    vli.displayTime = fs.predictedDisplayTime;
    vli.space = stageSpace;
    XrViewState vs{ XR_TYPE_VIEW_STATE };
    XrView views[2] = { { XR_TYPE_VIEW }, { XR_TYPE_VIEW } };
    uint32_t located = 0;
    require(pLocateViews(session, &vli, &vs, 2, &located, views) == XR_SUCCESS, "locateViews after pipe");
    const float midX = 0.5f * (views[0].pose.position.x + views[1].pose.position.x);
    const float midY = 0.5f * (views[0].pose.position.y + views[1].pose.position.y);
    require(std::fabs(midX - 1.25f) < 1e-3f && std::fabs(midY - 1.90f) < 1e-3f,
        "head pose updated via named pipe");

    uint32_t idx = 0;
    XrSwapchainImageAcquireInfo ai{ XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
    XrSwapchainImageWaitInfo wi{ XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
    wi.timeout = XR_INFINITE_DURATION;
    XrSwapchainImageReleaseInfo ri{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
    require(pAcquire(sw, &ai, &idx) == XR_SUCCESS, "capture acquire");
    require(pWaitImg(sw, &wi) == XR_SUCCESS, "capture wait");
    require(pRelease(sw, &ri) == XR_SUCCESS, "capture release");

    XrCompositionLayerProjectionView projViews[2] = {
      { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW },
      { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW },
    };
    for (int e = 0; e < 2; ++e) {
      projViews[e].pose = views[e].pose;
      projViews[e].fov = views[e].fov;
      projViews[e].subImage.swapchain = sw;
      projViews[e].subImage.imageRect = { { 0, 0 }, { 64, 64 } };
      projViews[e].subImage.imageArrayIndex = e;
    }
    XrCompositionLayerProjection proj{ XR_TYPE_COMPOSITION_LAYER_PROJECTION };
    proj.space = stageSpace;
    proj.viewCount = 2;
    proj.views = projViews;
    const XrCompositionLayerBaseHeader* layerPtr = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&proj);
    XrFrameEndInfo fei{ XR_TYPE_FRAME_END_INFO };
    fei.displayTime = fs.predictedDisplayTime;
    fei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    fei.layerCount = 1;
    fei.layers = &layerPtr;
    require(pEndFrame(session, &fei) == XR_SUCCESS, "capture endFrame");

    // Verify valid PNG files were written for both eyes
    const unsigned char kPngSig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    for (int e = 0; e < 2; ++e) {
      std::string pngPath = capDir + "\\pipe_shot_f000001_eye" + std::to_string(e) + ".png";
      FILE* pf = std::fopen(pngPath.c_str(), "rb");
      unsigned char hdr[8] = {};
      bool validPng = pf && std::fread(hdr, 1, 8, pf) == 8 && std::memcmp(hdr, kPngSig, 8) == 0;
      if (pf) std::fclose(pf);
      require(validPng, e == 0 ? "D3D12 eye0 PNG captured" : "D3D12 eye1 PNG captured");
      DeleteFileA(pngPath.c_str());
    }

    require(pDestroySwapchain(sw) == XR_SUCCESS, "destroy capture swapchain");
    require(pDestroySpace(stageSpace) == XR_SUCCESS, "destroy stage space");
    require(pEndSession(session) == XR_SUCCESS, "end control session");
    require(pDestroySession(session) == XR_SUCCESS, "destroy control session");
    d3d12Queue->Release();
    d3d12Device->Release();
  }

  DeleteFileA(ctrlFile.c_str());
  RemoveDirectoryA(capDir.c_str());
  SetEnvironmentVariableA("OXR_NULL_CONTROL", nullptr);
  SetEnvironmentVariableA("OXR_NULL_PIPE", nullptr);
  SetEnvironmentVariableA("OXR_NULL_CAPTURE_DIR", nullptr);
  SetEnvironmentVariableA("OXR_NULL_CAPTURE_EVERY", nullptr);
  require(pDestroyInstance(instance) == XR_SUCCESS, "destroy control instance");

  FreeLibrary(mod);

  if (g_failures == 0) {
    std::puts("openxr-null-runtime tests passed");
  }
  return g_failures == 0 ? 0 : 1;
}
