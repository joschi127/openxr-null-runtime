#include "runtime_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace oxr_null {

namespace {

constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;

std::string getEnv(const char* name) {
  char buffer[1024] = {};
  DWORD n = GetEnvironmentVariableA(name, buffer, sizeof(buffer));
  return n && n < sizeof(buffer) ? std::string(buffer, n) : std::string();
}

bool validFov(const XrFovf& f) {
  return std::isfinite(f.angleLeft) && std::isfinite(f.angleRight) &&
         std::isfinite(f.angleUp) && std::isfinite(f.angleDown) &&
         f.angleLeft < f.angleRight && f.angleDown < f.angleUp &&
         f.angleLeft > -1.55f && f.angleRight < 1.55f &&
         f.angleDown > -1.55f && f.angleUp < 1.55f;
}

std::mutex g_settingsMutex;
Settings g_activeSettings = readSettings();
std::mutex g_logMutex;

}  // namespace

Settings readSettings() {
  Settings s;

  std::string size = getEnv("OXR_NULL_SIZE");
  unsigned w = 0, h = 0;
  if (std::sscanf(size.c_str(), "%ux%u", &w, &h) == 2 &&
      w >= 16 && h >= 16 && w <= kMaxImageExtent && h <= kMaxImageExtent) {
    s.width = w;
    s.height = h;
  }

  std::string rate = getEnv("OXR_NULL_RATE");
  if (!rate.empty()) {
    s.rate = std::clamp(std::atof(rate.c_str()), 0.0, 1000.0);
  }

  std::string layers = getEnv("OXR_NULL_LAYERS");
  if (!layers.empty()) {
    s.layers = static_cast<uint32_t>(std::clamp(std::atoi(layers.c_str()), 1, 64));
  }

  std::string ipd = getEnv("OXR_NULL_IPD");
  if (!ipd.empty()) {
    double mm = std::clamp(std::atof(ipd.c_str()), 40.0, 90.0);
    s.ipdMeters = static_cast<float>(mm * 0.001);
  }

  std::string fov = getEnv("OXR_NULL_FOV");
  if (!fov.empty()) {
    float v[8] = {};
    int parsed = std::sscanf(fov.c_str(), "%f,%f,%f,%f,%f,%f,%f,%f",
        &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
    if (parsed == 8) {
      XrFovf f0{ v[0] * kDegToRad, v[1] * kDegToRad, v[2] * kDegToRad, v[3] * kDegToRad };
      XrFovf f1{ v[4] * kDegToRad, v[5] * kDegToRad, v[6] * kDegToRad, v[7] * kDegToRad };
      if (validFov(f0) && validFov(f1)) {
        s.fov[0] = f0;
        s.fov[1] = f1;
      }
    } else if (parsed == 4) {
      XrFovf f{ v[0] * kDegToRad, v[1] * kDegToRad, v[2] * kDegToRad, v[3] * kDegToRad };
      if (validFov(f)) {
        s.fov[0] = f;
        s.fov[1] = f;
      }
    }
  }

  std::string sysName = getEnv("OXR_NULL_SYSTEM_NAME");
  if (!sysName.empty()) {
    s.systemName = sysName.substr(0, XR_MAX_SYSTEM_NAME_SIZE - 1);
  }

  s.logPath = getEnv("OXR_NULL_LOG");
  s.awayPath = getEnv("OXR_NULL_AWAY");
  s.controlPath = getEnv("OXR_NULL_CONTROL");
  s.pipeName = getEnv("OXR_NULL_PIPE");
  s.captureDir = getEnv("OXR_NULL_CAPTURE_DIR");

  std::string captureEvery = getEnv("OXR_NULL_CAPTURE_EVERY");
  if (!captureEvery.empty()) {
    int n = std::atoi(captureEvery.c_str());
    if (n > 0) {
      s.captureEvery = static_cast<uint32_t>(n);
    }
  }
  return s;
}

const Settings& activeSettings() {
  return g_activeSettings;
}

void setActiveSettings(const Settings& s) {
  std::lock_guard<std::mutex> lock(g_settingsMutex);
  g_activeSettings = s;
}

void logLine(const char* format, ...) {
  std::string path;
  {
    std::lock_guard<std::mutex> lock(g_settingsMutex);
    path = g_activeSettings.logPath;
  }
  if (path.empty())
    return;

  char text[1024];
  va_list args;
  va_start(args, format);
  std::vsnprintf(text, sizeof(text), format, args);
  va_end(args);

  SYSTEMTIME t;
  GetLocalTime(&t);

  std::lock_guard<std::mutex> lock(g_logMutex);
  FILE* f = nullptr;
  if (fopen_s(&f, path.c_str(), "a") == 0 && f) {
    std::fprintf(f, "%02u:%02u:%02u.%03u %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, text);
    std::fclose(f);
  }
}

int64_t qpcFrequency() {
  static const int64_t frequency = [] {
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    return f.QuadPart > 0 ? f.QuadPart : 10000000LL;
  }();
  return frequency;
}

XrTime qpcToXrTime(LARGE_INTEGER qpc) {
  const int64_t freq = qpcFrequency();
  const int64_t sec = qpc.QuadPart / freq;
  const int64_t rem = qpc.QuadPart % freq;
  return sec * 1000000000LL + (rem * 1000000000LL) / freq;
}

LARGE_INTEGER xrTimeToQpc(XrTime time) {
  const int64_t freq = qpcFrequency();
  const int64_t sec = time / 1000000000LL;
  const int64_t rem = time % 1000000000LL;
  LARGE_INTEGER out{};
  out.QuadPart = sec * freq + (rem * freq) / 1000000000LL;
  return out;
}

int64_t nowNs() {
  LARGE_INTEGER c{};
  QueryPerformanceCounter(&c);
  return qpcToXrTime(c);
}

void sleepUntilNs(int64_t whenNs) {
  struct Timer {
    HANDLE handle = CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    ~Timer() {
      if (handle) CloseHandle(handle);
    }
  };

  static thread_local Timer threadTimer;
  HANDLE timer = threadTimer.handle;

  int64_t left = whenNs - nowNs();
  if (left <= 0)
    return;

  if (timer) {
    LARGE_INTEGER due{};
    due.QuadPart = -(left / 100);  // relative, 100 ns units
    if (due.QuadPart < 0 && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
      WaitForSingleObject(timer, INFINITE);
    }
  } else {
    Sleep(static_cast<DWORD>(left / 1000000));
  }

  while (nowNs() < whenNs) {
    YieldProcessor();
  }
}

XrResult copyString(uint32_t capacity, uint32_t* count, char* out, const std::string& text) {
  if (!count)
    return XR_ERROR_VALIDATION_FAILURE;
  *count = static_cast<uint32_t>(text.size() + 1);
  if (!capacity)
    return XR_SUCCESS;
  if (capacity < *count)
    return XR_ERROR_SIZE_INSUFFICIENT;
  std::memcpy(out, text.c_str(), text.size() + 1);
  return XR_SUCCESS;
}

bool selectDxgiAdapterLuid(LUID& outLuid, std::string& outName) {
  IDXGIFactory1* factory = nullptr;
  if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory) {
    return false;
  }

  bool found = false;
  bool foundHardware = false;
  IDXGIAdapter1* adapter = nullptr;
  for (UINT idx = 0; factory->EnumAdapters1(idx, &adapter) != DXGI_ERROR_NOT_FOUND; ++idx) {
    DXGI_ADAPTER_DESC1 desc{};
    if (SUCCEEDED(adapter->GetDesc1(&desc))) {
      const bool isSoftware = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
      if (!found || (!foundHardware && !isSoftware)) {
        outLuid = desc.AdapterLuid;
        char utf8[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, utf8, sizeof(utf8), nullptr, nullptr);
        outName = utf8;
        found = true;
        foundHardware = !isSoftware;
      }
    }
    adapter->Release();
    adapter = nullptr;
    if (foundHardware)
      break;
  }

  factory->Release();
  return found;
}

}  // namespace oxr_null
