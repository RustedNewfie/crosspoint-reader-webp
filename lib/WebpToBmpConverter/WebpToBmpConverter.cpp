#include "WebpToBmpConverter.h"

#if CROSSPOINT_WEBP

#include <Arduino.h>
#include <HalDisplay.h>
#include <HalMemory.h>
#include <Logging.h>
#include <WebpFile.h>

#include <algorithm>
#include <cstdint>

#include "BmpStreamWriter.h"

namespace {

constexpr int MAX_OUTPUT_DIMENSION = 3072;
constexpr uint32_t MAX_BMP_BYTES = 4 * 1024 * 1024;

struct Layout {
  int sourceX = 0;
  int sourceY = 0;
  int sourceWidth = 0;
  int sourceHeight = 0;
  int width = 0;
  int height = 0;
};

// Same geometry as the GIF cover path: crop center-crops the source to the
// target aspect and fills it; otherwise the output fits inside the target.
bool calculateLayout(int width, int height, int targetWidth, int targetHeight, bool crop, Layout& out) {
  if (width <= 0 || height <= 0 || targetWidth <= 0 || targetHeight <= 0 || targetWidth > MAX_OUTPUT_DIMENSION ||
      targetHeight > MAX_OUTPUT_DIMENSION) {
    return false;
  }
  out = {0, 0, width, height, targetWidth, targetHeight};
  if (crop) {
    if (static_cast<int64_t>(width) * targetHeight > static_cast<int64_t>(height) * targetWidth) {
      out.sourceWidth = std::max(1, height * targetWidth / targetHeight);
      out.sourceX = (width - out.sourceWidth) / 2;
    } else {
      out.sourceHeight = std::max(1, width * targetHeight / targetWidth);
      out.sourceY = (height - out.sourceHeight) / 2;
    }
  } else if (static_cast<int64_t>(width) * targetHeight > static_cast<int64_t>(height) * targetWidth) {
    out.height = std::max(1, height * targetWidth / width);
  } else {
    out.width = std::max(1, width * targetHeight / height);
  }
  return true;
}

struct SinkContext {
  BmpStreamWriter* output{nullptr};
  bool success{true};
  uint32_t lastYieldMs{0};
};

bool writeRow(void* context, int y, const uint8_t* grayRow, const uint8_t* /*alphaRow*/) {
  auto& ctx = *static_cast<SinkContext*>(context);
  const uint32_t now = millis();
  if (now - ctx.lastYieldMs >= 250) {
    ctx.lastYieldMs = now;
    vTaskDelay(1);
  }
  ctx.success = ctx.output->writeRow(grayRow, y);
  return ctx.success;
}

}  // namespace

bool WebpToBmpConverter::webpFileToBmpStreamInternal(HalFile& webpFile, Print& bmpOut, int targetWidth,
                                                     int targetHeight, bool oneBit, bool crop, bool originalThresholds,
                                                     bool gray8) {
  LOG_DBG("WEBP", "Converting WebP to %s BMP (target: %dx%d)", gray8 ? "gray8" : (oneBit ? "1-bit" : "2-bit"),
          targetWidth, targetHeight);

  size_t fileSize = 0;
  auto fileData = WebpSupport::readFileToPsram(webpFile, fileSize);
  if (!fileData) return false;

  WebpSupport::Info info;
  if (!WebpSupport::probe(fileData.get(), fileSize, info)) {
    LOG_ERR("WEBP", "Invalid WebP header");
    return false;
  }

  Layout layout;
  if (!calculateLayout(info.width, info.height, targetWidth, targetHeight, crop, layout)) {
    LOG_ERR("WEBP", "Invalid WebP output dimensions: %dx%d", targetWidth, targetHeight);
    return false;
  }
  const uint32_t bitsPerPixel = gray8 ? 8 : (oneBit ? 1 : 2);
  const uint32_t rowBytes = ((static_cast<uint32_t>(layout.width) * bitsPerPixel + 31) / 32) * 4;
  const uint32_t headerBytes = 54 + (1u << bitsPerPixel) * 4;
  if (static_cast<uint64_t>(rowBytes) * layout.height + headerBytes > MAX_BMP_BYTES) {
    LOG_ERR("WEBP", "WebP BMP exceeds output byte limit");
    return false;
  }

  const size_t scratchBytes = static_cast<size_t>(layout.width) * layout.height * 4;
  auto scratch = HalMemory::allocatePsram(scratchBytes);
  if (!scratch) {
    LOG_ERR("WEBP", "OOM: WebP output buffer (%u bytes PSRAM)", static_cast<unsigned>(scratchBytes));
    return false;
  }

  BmpStreamWriter output;
  if (!output.begin(bmpOut, layout.width, layout.height, oneBit, originalThresholds, gray8)) {
    return false;
  }

  SinkContext ctx;
  ctx.output = &output;
  ctx.lastYieldMs = millis();
  const WebpSupport::Crop sourceCrop{layout.sourceX, layout.sourceY, layout.sourceWidth, layout.sourceHeight};
  const WebpSupport::Status status =
      WebpSupport::decodeToGrayRows(fileData.get(), fileSize, sourceCrop, layout.width, layout.height,
                                    /*wantAlpha=*/false, /*fast=*/false, writeRow, &ctx, scratch.get(), scratchBytes);
  if (status != WebpSupport::Status::Ok) {
    LOG_ERR("WEBP", "WebP BMP conversion failed (%s)", WebpSupport::statusName(status));
    return false;
  }
  if (info.animated) {
    LOG_INF("WEBP", "Animated WebP detected - using first frame only for BMP conversion");
  }
  LOG_DBG("WEBP", "Successfully converted WebP to BMP");
  return ctx.success;
}

bool WebpToBmpConverter::webpFileToBmpStream(HalFile& webpFile, Print& bmpOut, bool crop, bool originalThresholds) {
  const int targetWidth = display.getDisplayHeight();
  const int targetHeight = display.getDisplayWidth();
  return webpFileToBmpStreamInternal(webpFile, bmpOut, targetWidth, targetHeight, false, crop, originalThresholds);
}

bool WebpToBmpConverter::webpFileTo1BitBmpStreamWithSize(HalFile& webpFile, Print& bmpOut, int targetMaxWidth,
                                                         int targetMaxHeight) {
  return webpFileToBmpStreamInternal(webpFile, bmpOut, targetMaxWidth, targetMaxHeight, true, false, false);
}

bool WebpToBmpConverter::webpFileToGray8BmpStream(HalFile& webpFile, Print& bmpOut, bool crop) {
  const int targetWidth = display.getDisplayHeight();
  const int targetHeight = display.getDisplayWidth();
  return webpFileToBmpStreamInternal(webpFile, bmpOut, targetWidth, targetHeight, false, crop, false, true);
}

#endif  // CROSSPOINT_WEBP
