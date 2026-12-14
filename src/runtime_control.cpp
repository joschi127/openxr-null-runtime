#include "runtime_internal.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>

namespace oxr_null {
namespace {

constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;

Quat eulerDegToQuat(float yawDeg, float pitchDeg, float rollDeg) {
  // OpenXR right-handed Y-up (-Z forward): yaw around Y, pitch around X, roll around Z.
  const float cy = std::cos(yawDeg * kDegToRad * 0.5f);
  const float sy = std::sin(yawDeg * kDegToRad * 0.5f);
  const float cp = std::cos(pitchDeg * kDegToRad * 0.5f);
  const float sp = std::sin(pitchDeg * kDegToRad * 0.5f);
  const float cr = std::cos(rollDeg * kDegToRad * 0.5f);
  const float sr = std::sin(rollDeg * kDegToRad * 0.5f);

  // q = qY * qX * qZ
  Quat q;
  q.w = cy * cp * cr + sy * sp * sr;
  q.x = cy * sp * cr + sy * cp * sr;
  q.y = sy * cp * cr - cy * sp * sr;
  q.z = cy * cp * sr - sy * sp * cr;
  return q;
}

Quat normalizeQuat(float x, float y, float z, float w) {
  float n = std::sqrt(x * x + y * y + z * z + w * w);
  if (n > 0.0f) return { x / n, y / n, z / n, w / n };
  return {};
}

const Pose kDefaultHeadPose  = { {}, { 0.0f, kDefaultHeadHeight, 0.0f } };
const Pose kDefaultLeftHand  = { {}, { -0.2f, 1.1f, -0.3f } };
const Pose kDefaultRightHand = { {}, {  0.2f, 1.1f, -0.3f } };

struct ActionStateRecord {
  ActionSnapshot pending;
  ActionSnapshot synced;
  bool dirty = false;
};

std::mutex g_ctrlMutex;
Pose g_headPose = kDefaultHeadPose;
Pose g_handPose[2] = { kDefaultLeftHand, kDefaultRightHand };
std::unordered_map<std::string, ActionStateRecord> g_actionStates;
std::deque<std::string> g_captureQueue;

std::string g_controlPath;
FILETIME g_lastControlMtime{};
bool g_hasControlMtime = false;

std::string g_pipeName;
std::atomic<bool> g_pipeStop{ false };
HANDLE g_pipeStopEvent = nullptr;
std::thread g_pipeThread;

void resetAllLocked() {
  g_headPose = kDefaultHeadPose;
  g_handPose[0] = kDefaultLeftHand;
  g_handPose[1] = kDefaultRightHand;
  g_actionStates.clear();
  g_captureQueue.clear();
}

void applyCommandLineLocked(const std::string& rawLine) {
  std::string line = rawLine;
  size_t hashPos = line.find('#');
  if (hashPos != std::string::npos) line.resize(hashPos);

  std::istringstream iss(line);
  std::string cmd;
  if (!(iss >> cmd))
    return;

  if (cmd == "reset") {
    resetAllLocked();
    return;
  }

  if (cmd == "capture") {
    std::string prefix;
    if (!(iss >> prefix)) prefix = "frame";
    g_captureQueue.push_back(prefix);
    return;
  }

  if (cmd == "head") {
    std::string sub;
    if (!(iss >> sub)) return;
    if (sub == "reset") {
      g_headPose = kDefaultHeadPose;
    } else if (sub == "pos") {
      float x, y, z;
      if (iss >> x >> y >> z) g_headPose.p = { x, y, z };
    } else if (sub == "rot") {
      float yaw, pitch, roll = 0.0f;
      if (iss >> yaw >> pitch) {
        iss >> roll;
        g_headPose.q = eulerDegToQuat(yaw, pitch, roll);
      }
    } else if (sub == "quat") {
      float x, y, z, w;
      if (iss >> x >> y >> z >> w) g_headPose.q = normalizeQuat(x, y, z, w);
    }
    return;
  }

  if (cmd == "hand") {
    std::string which, sub;
    if (!(iss >> which >> sub)) return;
    int idx = (which == "left") ? 0 : (which == "right") ? 1 : -1;
    if (idx < 0) return;
    if (sub == "reset") {
      g_handPose[idx] = (idx == 0) ? kDefaultLeftHand : kDefaultRightHand;
    } else if (sub == "pos") {
      float x, y, z;
      if (iss >> x >> y >> z) g_handPose[idx].p = { x, y, z };
    } else if (sub == "rot") {
      float yaw, pitch, roll = 0.0f;
      if (iss >> yaw >> pitch) {
        iss >> roll;
        g_handPose[idx].q = eulerDegToQuat(yaw, pitch, roll);
      }
    } else if (sub == "quat") {
      float x, y, z, w;
      if (iss >> x >> y >> z >> w) g_handPose[idx].q = normalizeQuat(x, y, z, w);
    }
    return;
  }

  if (cmd == "action") {
    std::string type, name;
    if (!(iss >> type >> name)) return;
    auto& rec = g_actionStates[name];
    if (type == "bool") {
      int v = 0;
      if (iss >> v) {
        bool b = (v != 0);
        if (rec.pending.boolValue != b) {
          rec.pending.boolValue = b;
          rec.dirty = true;
        }
      }
    } else if (type == "float") {
      float v = 0.0f;
      if (iss >> v) {
        if (rec.pending.floatValue != v) {
          rec.pending.floatValue = v;
          rec.dirty = true;
        }
      }
    } else if (type == "vec2") {
      float x = 0.0f, y = 0.0f;
      if (iss >> x >> y) {
        if (rec.pending.vec2Value.x != x || rec.pending.vec2Value.y != y) {
          rec.pending.vec2Value = { x, y };
          rec.dirty = true;
        }
      }
    } else if (type == "active") {
      int v = 1;
      if (iss >> v) {
        bool a = (v != 0);
        if (rec.pending.isActive != a) {
          rec.pending.isActive = a;
          rec.dirty = true;
        }
      }
    }
  }
}

void processTextBlock(const std::string& block) {
  std::lock_guard<std::mutex> lock(g_ctrlMutex);
  std::istringstream iss(block);
  std::string line;
  while (std::getline(iss, line)) {
    applyCommandLineLocked(line);
  }
}

void pipeServerMain() {
  std::string name;
  {
    std::lock_guard<std::mutex> lock(g_ctrlMutex);
    name = g_pipeName;
  }
  if (name.empty()) return;

  while (!g_pipeStop.load(std::memory_order_acquire)) {
    HANDLE pipe = CreateNamedPipeA(
        name.c_str(),
        PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
        4, 0, 4096, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
      Sleep(50);
      continue;
    }

    HANDLE ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    OVERLAPPED ov{};
    ov.hEvent = ioEvent;

    bool connected = ConnectNamedPipe(pipe, &ov) != FALSE;
    if (!connected) {
      DWORD err = GetLastError();
      if (err == ERROR_PIPE_CONNECTED) {
        connected = true;
      } else if (err == ERROR_IO_PENDING) {
        HANDLE waits[2] = { g_pipeStopEvent, ioEvent };
        DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        if (w == WAIT_OBJECT_0 + 1) {
          DWORD dummy = 0;
          connected = GetOverlappedResult(pipe, &ov, &dummy, FALSE) != FALSE;
        } else {
          CancelIoEx(pipe, &ov);
        }
      }
    }

    if (connected && !g_pipeStop.load(std::memory_order_acquire)) {
      std::string buffer;
      char chunk[1024];
      while (!g_pipeStop.load(std::memory_order_acquire)) {
        ResetEvent(ioEvent);
        OVERLAPPED rov{};
        rov.hEvent = ioEvent;
        DWORD bytesRead = 0;
        BOOL ok = ReadFile(pipe, chunk, sizeof(chunk), &bytesRead, &rov);
        if (!ok) {
          DWORD err = GetLastError();
          if (err == ERROR_IO_PENDING) {
            HANDLE waits[2] = { g_pipeStopEvent, ioEvent };
            DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
            if (w == WAIT_OBJECT_0 + 1) {
              ok = GetOverlappedResult(pipe, &rov, &bytesRead, FALSE);
            } else {
              CancelIoEx(pipe, &rov);
              break;
            }
          } else {
            break;
          }
        }
        if (!ok || bytesRead == 0) break;
        buffer.append(chunk, bytesRead);
        size_t nl = 0;
        while ((nl = buffer.find('\n')) != std::string::npos) {
          std::string line = buffer.substr(0, nl);
          buffer.erase(0, nl + 1);
          std::lock_guard<std::mutex> lock(g_ctrlMutex);
          applyCommandLineLocked(line);
        }
      }
      if (!buffer.empty()) {
        std::lock_guard<std::mutex> lock(g_ctrlMutex);
        applyCommandLineLocked(buffer);
      }
    }

    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
    if (ioEvent) CloseHandle(ioEvent);
  }
}

}  // namespace

void controlStart(const Settings& s) {
  controlStop();
  {
    std::lock_guard<std::mutex> lock(g_ctrlMutex);
    resetAllLocked();
    g_controlPath = s.controlPath;
    g_hasControlMtime = false;
    g_pipeName = s.pipeName;
  }

  controlPoll();

  if (!s.pipeName.empty()) {
    g_pipeStop.store(false, std::memory_order_release);
    g_pipeStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_pipeThread = std::thread(pipeServerMain);
    logLine("control pipe listening on %s", s.pipeName.c_str());
  }
  if (!s.controlPath.empty()) {
    logLine("control file active: %s", s.controlPath.c_str());
  }
}

void controlStop() {
  g_pipeStop.store(true, std::memory_order_release);
  if (g_pipeStopEvent) {
    SetEvent(g_pipeStopEvent);
  }
  if (g_pipeThread.joinable()) {
    g_pipeThread.join();
  }
  if (g_pipeStopEvent) {
    CloseHandle(g_pipeStopEvent);
    g_pipeStopEvent = nullptr;
  }
  std::lock_guard<std::mutex> lock(g_ctrlMutex);
  resetAllLocked();
  g_controlPath.clear();
  g_pipeName.clear();
  g_hasControlMtime = false;
}

void controlPoll() {
  std::string path;
  {
    std::lock_guard<std::mutex> lock(g_ctrlMutex);
    path = g_controlPath;
  }
  if (path.empty()) return;

  WIN32_FILE_ATTRIBUTE_DATA attr{};
  if (!GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &attr))
    return;

  {
    std::lock_guard<std::mutex> lock(g_ctrlMutex);
    if (g_hasControlMtime &&
        CompareFileTime(&attr.ftLastWriteTime, &g_lastControlMtime) == 0) {
      return;
    }
    g_lastControlMtime = attr.ftLastWriteTime;
    g_hasControlMtime = true;
  }

  FILE* f = nullptr;
  if (fopen_s(&f, path.c_str(), "rb") != 0 || !f)
    return;
  std::string content;
  char buf[1024];
  size_t n = 0;
  while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
    content.append(buf, n);
  }
  std::fclose(f);

  processTextBlock(content);
}

Pose controlHeadPose() {
  std::lock_guard<std::mutex> lock(g_ctrlMutex);
  return g_headPose;
}

Pose controlHandPose(int hand) {
  std::lock_guard<std::mutex> lock(g_ctrlMutex);
  if (hand == 0) return g_handPose[0];
  if (hand == 1) return g_handPose[1];
  return g_headPose;
}

void controlSyncActions(XrTime syncTime) {
  controlPoll();
  std::lock_guard<std::mutex> lock(g_ctrlMutex);
  for (auto& kv : g_actionStates) {
    ActionStateRecord& rec = kv.second;
    if (rec.dirty) {
      rec.synced = rec.pending;
      rec.synced.changedSinceLastSync = true;
      rec.synced.lastChangeTime = syncTime;
      rec.dirty = false;
    } else {
      rec.synced.changedSinceLastSync = false;
    }
  }
}

ActionSnapshot controlGetActionState(const std::string& actionName) {
  std::lock_guard<std::mutex> lock(g_ctrlMutex);
  auto it = g_actionStates.find(actionName);
  if (it != g_actionStates.end()) {
    return it->second.synced;
  }
  return ActionSnapshot{};
}

bool controlPopCaptureRequest(std::string& outPrefix) {
  std::lock_guard<std::mutex> lock(g_ctrlMutex);
  if (g_captureQueue.empty()) return false;
  outPrefix = g_captureQueue.front();
  g_captureQueue.pop_front();
  return true;
}

}  // namespace oxr_null
