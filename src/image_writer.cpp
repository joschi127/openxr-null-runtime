#include "runtime_internal.h"

#include <wincodec.h>
#include <objbase.h>

#include <string>
#include <vector>

namespace oxr_null {

namespace {

std::wstring utf8ToWide(const std::string& utf8) {
  if (utf8.empty()) return {};
  int len = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
  if (len <= 0) return {};
  std::wstring wide(static_cast<size_t>(len - 1), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, wide.data(), len);
  return wide;
}

void ensureParentDirectory(const std::wstring& filePath) {
  size_t pos = filePath.find_last_of(L"\\/");
  if (pos == std::wstring::npos) return;
  std::wstring dir = filePath.substr(0, pos);
  for (size_t i = 0; i < dir.size(); ++i) {
    if (dir[i] == L'\\' || dir[i] == L'/') {
      if (i > 0 && dir[i - 1] != L':') {
        CreateDirectoryW(dir.substr(0, i).c_str(), nullptr);
      }
    }
  }
  CreateDirectoryW(dir.c_str(), nullptr);
}

}  // namespace

bool writePngFile(const std::string& path, uint32_t width, uint32_t height,
    const uint8_t* rgba, uint32_t rowPitch) {
  if (path.empty() || !rgba || width == 0 || height == 0 || rowPitch < width * 4)
    return false;

  std::wstring wpath = utf8ToWide(path);
  if (wpath.empty())
    return false;
  ensureParentDirectory(wpath);

  // Convert RGBA8 to opaque 24-bit BGR, which WIC's PNG encoder natively
  // accepts without channel swapping and without transparent alpha artifacts
  // from opaque swapchains that leave alpha uninitialized or zeroed.
  const uint32_t bgrStride = width * 3;
  std::vector<uint8_t> bgr(static_cast<size_t>(bgrStride) * height);
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* sRow = rgba + static_cast<size_t>(y) * rowPitch;
    uint8_t* dRow = bgr.data() + static_cast<size_t>(y) * bgrStride;
    for (uint32_t x = 0; x < width; ++x) {
      dRow[x * 3 + 0] = sRow[x * 4 + 2];  // B
      dRow[x * 3 + 1] = sRow[x * 4 + 1];  // G
      dRow[x * 3 + 2] = sRow[x * 4 + 0];  // R
    }
  }

  HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  bool shouldUninit = SUCCEEDED(hrInit);
  if (FAILED(hrInit) && hrInit != RPC_E_CHANGED_MODE)
    return false;

  IWICImagingFactory* factory = nullptr;
  IWICStream* stream = nullptr;
  IWICBitmapEncoder* encoder = nullptr;
  IWICBitmapFrameEncode* frame = nullptr;
  bool ok = false;

  do {
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory))) || !factory) {
      break;
    }
    if (FAILED(factory->CreateStream(&stream)) || !stream)
      break;
    if (FAILED(stream->InitializeFromFilename(wpath.c_str(), GENERIC_WRITE)))
      break;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) || !encoder)
      break;
    if (FAILED(encoder->Initialize(stream, WICBitmapEncoderNoCache)))
      break;
    if (FAILED(encoder->CreateNewFrame(&frame, nullptr)) || !frame)
      break;
    if (FAILED(frame->Initialize(nullptr)))
      break;
    if (FAILED(frame->SetSize(width, height)))
      break;

    WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat24bppBGR;
    if (FAILED(frame->SetPixelFormat(&pixelFormat)))
      break;

    const UINT bufferSize = bgrStride * height;
    if (FAILED(frame->WritePixels(height, bgrStride, bufferSize, bgr.data())))
      break;
    if (FAILED(frame->Commit()))
      break;
    if (FAILED(encoder->Commit()))
      break;
    ok = true;
  } while (false);

  if (frame) frame->Release();
  if (encoder) encoder->Release();
  if (stream) stream->Release();
  if (factory) factory->Release();
  if (shouldUninit) CoUninitialize();
  return ok;
}

}  // namespace oxr_null
