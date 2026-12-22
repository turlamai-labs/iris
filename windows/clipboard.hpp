#pragma once

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace iris {

// Puts a PNG file on the clipboard in the two formats Windows apps accept
// most widely: a 32-bit CF_DIB built from the decoded pixels (classic
// apps, Paint, Office) and the original bytes under the registered "PNG"
// format (modern apps keep full fidelity). Returns false and leaves the
// clipboard untouched when the file cannot be decoded.
inline bool CopyPngToClipboard(HWND owner, std::filesystem::path const& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::vector<unsigned char> png((std::istreambuf_iterator<char>(in)),
                                  std::istreambuf_iterator<char>());
  if (png.empty()) return false;

  Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
  Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
  Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
  Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
  UINT width = 0;
  UINT height = 0;
  std::vector<unsigned char> bgra;

  bool decoded = false;
  if (SUCCEEDED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                   __uuidof(IWICImagingFactory), &factory)) &&
      SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                   WICDecodeMetadataCacheOnDemand, &decoder)) &&
      SUCCEEDED(decoder->GetFrame(0, &frame)) &&
      SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
      SUCCEEDED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA,
                                      WICBitmapDitherTypeNone, nullptr, 0.0,
                                      WICBitmapPaletteTypeCustom)) &&
      SUCCEEDED(converter->GetSize(&width, &height)) && width > 0 && height > 0) {
    bgra.resize(static_cast<std::size_t>(width) * height * 4);
    decoded = SUCCEEDED(converter->CopyPixels(nullptr, width * 4,
                                              static_cast<UINT>(bgra.size()), bgra.data()));
  }

  // Screen captures are opaque; force alpha to 255 so apps that honour
  // alpha do not paste a transparent picture.
  for (std::size_t i = 3; i < bgra.size(); i += 4) bgra[i] = 0xFF;

  // CF_DIB stores rows bottom-up; WIC hands them over top-down.
  std::vector<unsigned char> dib_pixels;
  if (decoded) {
    dib_pixels.resize(bgra.size());
    auto const row = static_cast<std::size_t>(width) * 4;
    for (UINT y = 0; y < height; ++y) {
      std::copy_n(bgra.begin() + static_cast<std::size_t>(height - 1 - y) * row, row,
                  dib_pixels.begin() + static_cast<std::size_t>(y) * row);
    }
  }

  BITMAPINFOHEADER header{};
  header.biSize = sizeof(header);
  header.biWidth = static_cast<LONG>(width);
  header.biHeight = static_cast<LONG>(height);
  header.biPlanes = 1;
  header.biBitCount = 32;
  header.biCompression = BI_RGB;
  header.biSizeImage = static_cast<DWORD>(dib_pixels.size());

  auto const png_format = ::RegisterClipboardFormatW(L"PNG");
  if (!::OpenClipboard(owner)) return false;
  bool ok = false;
  if (::EmptyClipboard()) {
    if (decoded) {
      auto const size = sizeof(header) + dib_pixels.size();
      auto const handle = ::GlobalAlloc(GMEM_MOVEABLE, size);
      if (handle) {
        auto const target = ::GlobalLock(handle);
        if (target) {
          std::memcpy(target, &header, sizeof(header));
          std::memcpy(static_cast<unsigned char*>(target) + sizeof(header),
                      dib_pixels.data(), dib_pixels.size());
          ::GlobalUnlock(handle);
          ok = ::SetClipboardData(CF_DIB, handle) != nullptr;
        }
        if (!ok) ::GlobalFree(handle);
      }
    }
    if (ok && png_format) {
      auto const handle = ::GlobalAlloc(GMEM_MOVEABLE, png.size());
      if (handle) {
        auto const target = ::GlobalLock(handle);
        if (target) {
          std::memcpy(target, png.data(), png.size());
          ::GlobalUnlock(handle);
          if (!::SetClipboardData(png_format, handle)) ::GlobalFree(handle);
        } else {
          ::GlobalFree(handle);
        }
      }
    }
  }
  ::CloseClipboard();
  return ok;
}

}  // namespace iris
