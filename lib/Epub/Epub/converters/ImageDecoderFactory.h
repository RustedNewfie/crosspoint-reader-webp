#pragma once
#include <WebpSupport.h>

#include <cstdint>
#include <memory>
#include <string>

#include "ImageToFramebufferDecoder.h"

class JpegToFramebufferConverter;
class PngToFramebufferConverter;
class GifToFramebufferConverter;
#if CROSSPOINT_WEBP
class WebpToFramebufferConverter;
#endif

class ImageDecoderFactory {
 public:
  // Returns non-owning pointer - factory owns the decoder lifetime
  static ImageToFramebufferDecoder* getDecoder(const std::string& imagePath);
  static bool isFormatSupported(const std::string& imagePath);

 private:
  static std::unique_ptr<JpegToFramebufferConverter> jpegDecoder;
  static std::unique_ptr<PngToFramebufferConverter> pngDecoder;
  static std::unique_ptr<GifToFramebufferConverter> gifDecoder;
#if CROSSPOINT_WEBP
  static std::unique_ptr<WebpToFramebufferConverter> webpDecoder;
#endif
};
