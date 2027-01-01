#include "WebpToFramebufferConverter.h"

#if CROSSPOINT_WEBP

#include <Arduino.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalMemory.h>
#include <Logging.h>
#include <WebpFile.h>

#include <algorithm>
#include <cstring>

#include "DirectPixelWriter.h"
#include "DitherUtils.h"
#include "PixelCache.h"

namespace {

struct WebpContext {
  GfxRenderer* renderer{nullptr};
  const RenderConfig* config{nullptr};
  int screenWidth{0};
  int screenHeight{0};
  int dstWidth{0};
  int dstHeight{0};
  PixelCache cache;
  bool caching{false};
  bool success{true};
  uint32_t lastYieldMs{0};
};

// Same ordered alpha threshold the PNG converter uses for preserveAlpha:
// semi-transparent pixels ink in a Bayer pattern instead of a hard cutoff.
uint8_t alphaThreshold4x4(const int x, const int y) {
  static constexpr uint8_t BAYER_4X4[16] = {0, 128, 32, 160, 192, 64, 224, 96, 48, 176, 16, 144, 240, 112, 208, 80};
  return BAYER_4X4[((y & 0x03) << 2) | (x & 0x03)];
}

bool writeRow(void* context, int dstY, const uint8_t* grayRow, const uint8_t* alphaRow) {
  auto& ctx = *static_cast<WebpContext*>(context);
  ImageToFramebufferDecoder::yieldDuringDecode(ctx.lastYieldMs);

  const int outY = ctx.config->y + dstY;
  if (outY < 0 || outY >= ctx.screenHeight) return true;

  DirectPixelWriter pw;
  pw.init(*ctx.renderer);
  pw.beginRow(outY);

  DirectCacheWriter cw;
  if (ctx.caching) {
    if (!ctx.cache.advanceTo(dstY)) {
      ctx.caching = false;  // keep rendering; finalize() drops the partial cache
    } else {
      cw.init(ctx.cache.buffer, ctx.cache.bytesPerRow, ctx.cache.bandRows, ctx.cache.originX);
      cw.beginRow(outY, ctx.config->y + ctx.cache.bandStart);
    }
  }

  const bool useDithering = ctx.config->useDithering;
  for (int dstX = 0; dstX < ctx.dstWidth; ++dstX) {
    const int outX = ctx.config->x + dstX;
    if (outX < 0 || outX >= ctx.screenWidth) continue;
    const uint8_t alpha = alphaRow ? alphaRow[dstX] : 255;
    if (alpha < 8 || alpha <= alphaThreshold4x4(outX, outY)) continue;
    uint8_t ditheredGray;
    if (useDithering) {
      ditheredGray = applyBayerDither4Level(grayRow[dstX], outX, outY);
    } else {
      ditheredGray = grayRow[dstX] >> 6;
    }
    pw.writePixel(outX, ditheredGray, alphaRow != nullptr);
    if (ctx.caching) cw.writePixel(outX, ditheredGray);
  }
  return true;
}

}  // namespace

bool WebpToFramebufferConverter::getDimensionsStatic(const std::string& imagePath, ImageDimensions& out) {
  // Probe from the first bytes only; the fallback path that reaches here has
  // already failed the streaming header probe, so avoid reading a whole
  // multi-MB file just for dimensions.
  HalFile file;
  if (!Storage.openFileForRead("WEBP", imagePath, file)) {
    LOG_ERR("WEBP", "Failed to open WebP for dimensions: %s", imagePath.c_str());
    return false;
  }
  uint8_t header[4096];
  const int read = file.read(header, sizeof(header));
  file.close();
  WebpSupport::Info info;
  if (read <= 0 || !WebpSupport::probe(header, static_cast<size_t>(read), info)) {
    LOG_ERR("WEBP", "Failed to read WebP dimensions: %s", imagePath.c_str());
    return false;
  }
  return validateAndStoreDimensions(info.width, info.height, out, "WebP");
}

bool WebpToFramebufferConverter::decodeToFramebuffer(const std::string& imagePath, GfxRenderer& renderer,
                                                     const RenderConfig& config) {
  LOG_DBG("WEBP", "Decoding WebP: %s", imagePath.c_str());

  size_t fileSize = 0;
  auto fileData = WebpSupport::readPathToPsram(imagePath, fileSize);
  if (!fileData) return false;

  WebpSupport::Info info;
  if (!WebpSupport::probe(fileData.get(), fileSize, info)) {
    LOG_ERR("WEBP", "Not a WebP stream: %s", imagePath.c_str());
    return false;
  }
  ImageDimensions sourceDimensions;
  if (!validateAndStoreDimensions(info.width, info.height, sourceDimensions, "WebP")) return false;

  const int cropLeft = static_cast<int>(info.width * std::clamp(config.sourceCropX, 0.0f, 0.99f) / 2.0f);
  const int cropTop = static_cast<int>(info.height * std::clamp(config.sourceCropY, 0.0f, 0.99f) / 2.0f);
  const int visibleWidth = info.width - 2 * cropLeft;
  const int visibleHeight = info.height - 2 * cropTop;
  if (visibleWidth <= 0 || visibleHeight <= 0) {
    LOG_ERR("WEBP", "WebP crop leaves no visible pixels: %s", imagePath.c_str());
    return false;
  }

  int dstWidth;
  int dstHeight;
  if (config.useExactDimensions && config.maxWidth > 0 && config.maxHeight > 0) {
    dstWidth = config.maxWidth;
    dstHeight = config.maxHeight;
  } else {
    const float scaleX = static_cast<float>(config.maxWidth) / visibleWidth;
    const float scaleY = static_cast<float>(config.maxHeight) / visibleHeight;
    float scale = std::min(scaleX, scaleY);
    if (scale > 1.0f) scale = 1.0f;  // Don't upscale
    dstWidth = static_cast<int>(visibleWidth * scale);
    dstHeight = static_cast<int>(visibleHeight * scale);
  }
  if (dstWidth <= 0 || dstHeight <= 0) {
    LOG_ERR("WEBP", "Degenerate output dimensions %dx%d for %s", dstWidth, dstHeight, imagePath.c_str());
    return false;
  }

  // Scaled RGBA output, sized by the destination (screen-bound), in PSRAM.
  const size_t scratchBytes = static_cast<size_t>(dstWidth) * dstHeight * 4;
  auto scratch = HalMemory::allocatePsram(scratchBytes);
  if (!scratch) {
    LOG_ERR("WEBP", "OOM: WebP output buffer (%u bytes PSRAM)", static_cast<unsigned>(scratchBytes));
    return false;
  }

  WebpContext ctx;
  ctx.renderer = &renderer;
  ctx.config = &config;
  ctx.screenWidth = renderer.getScreenWidth();
  ctx.screenHeight = renderer.getScreenHeight();
  ctx.dstWidth = dstWidth;
  ctx.dstHeight = dstHeight;
  ctx.caching = !config.preserveAlpha && !config.cachePath.empty();
  if (ctx.caching && !ctx.cache.begin(config.cachePath, dstWidth, dstHeight, config.x, config.y, 1)) {
    LOG_ERR("WEBP", "Failed to start cache stream, continuing without caching");
    ctx.caching = false;
  }

  LOG_DBG("WEBP", "WebP %dx%d%s%s%s -> %dx%d, free PSRAM %u", info.width, info.height, info.lossless ? " lossless" : "",
          info.hasAlpha ? " alpha" : "", info.animated ? " animated" : "", dstWidth, dstHeight,
          static_cast<unsigned>(HalMemory::getPsramHeap().freeBytes));
  ctx.lastYieldMs = millis();
  const unsigned long decodeStart = ctx.lastYieldMs;
  const WebpSupport::Crop crop{cropLeft, cropTop, visibleWidth, visibleHeight};
  const WebpSupport::Status status =
      WebpSupport::decodeToGrayRows(fileData.get(), fileSize, crop, dstWidth, dstHeight, config.preserveAlpha,
                                    config.performanceMode, writeRow, &ctx, scratch.get(), scratchBytes);
  if (status != WebpSupport::Status::Ok) {
    LOG_ERR("WEBP", "WebP decode failed (%s): %s", WebpSupport::statusName(status), imagePath.c_str());
    if (ctx.caching) ctx.cache.abort();
    return false;
  }
  if (info.animated) {
    warnUnsupportedFeature("animation (using first frame only)", imagePath);
  }
  LOG_DBG("WEBP", "WebP decoding complete - render time: %lu ms", millis() - decodeStart);

  if (ctx.caching) {
    ctx.cache.finalize();
  }
  return true;
}

bool WebpToFramebufferConverter::supportsFormat(const std::string& extension) {
  return FsHelpers::hasWebpExtension(extension);
}

#endif  // CROSSPOINT_WEBP
