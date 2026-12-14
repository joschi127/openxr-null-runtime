// Loads an OpenXR loader DLL and queries instance extensions to verify that
// the loader accepts the runtime pointed to by XR_RUNTIME_JSON.
// Set XR_LOADER_DEBUG=all for detailed loader diagnostics.
//
// Usage: loader_probe [path-to-openxr_loader.dll]

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define XR_NO_PROTOTYPES
#include <openxr/openxr.h>

#include <cstdio>
#include <vector>

int main(int argc, char** argv) {
  const char* loaderPath = argc > 1 ? argv[1] : "openxr_loader.dll";
  HMODULE loader = LoadLibraryA(loaderPath);
  if (!loader) {
    std::printf("failed to load %s (error %lu)\n", loaderPath, GetLastError());
    return 1;
  }

  auto gipa = reinterpret_cast<PFN_xrGetInstanceProcAddr>(
      GetProcAddress(loader, "xrGetInstanceProcAddr"));
  if (!gipa) {
    std::printf("xrGetInstanceProcAddr not found in %s\n", loaderPath);
    return 1;
  }

  PFN_xrVoidFunction fn = nullptr;
  gipa(XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties", &fn);
  auto enumerate = reinterpret_cast<PFN_xrEnumerateInstanceExtensionProperties>(fn);
  if (!enumerate) {
    std::printf("xrEnumerateInstanceExtensionProperties unavailable\n");
    return 1;
  }

  uint32_t count = 0;
  XrResult r = enumerate(nullptr, 0, &count, nullptr);
  std::printf("xrEnumerateInstanceExtensionProperties: %d (%u extensions)\n",
      static_cast<int>(r), count);
  if (XR_FAILED(r))
    return 1;

  std::vector<XrExtensionProperties> exts(count, XrExtensionProperties{ XR_TYPE_EXTENSION_PROPERTIES });
  r = enumerate(nullptr, count, &count, exts.data());
  if (XR_SUCCEEDED(r)) {
    for (uint32_t i = 0; i < count; ++i) {
      std::printf("  %s (v%u)\n", exts[i].extensionName, exts[i].extensionVersion);
    }
  }
  return XR_SUCCEEDED(r) ? 0 : 1;
}
