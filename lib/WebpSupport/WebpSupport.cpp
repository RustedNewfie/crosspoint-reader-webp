#include "WebpSupport.h"

#if CROSSPOINT_WEBP

#include <webp/decode.h>
#include <webp/demux.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>

namespace WebpSupport {
namespace {

Status statusFromVp8(VP8StatusCode code) {
  switch (code) {
    case VP8_STATUS_OK:
      return Status::Ok;
    case VP8_STATUS_OUT_OF_MEMORY:
      return Status::OutOfMemory;
    case VP8_STATUS_INVALID_PARAM:
    case VP8_STATUS_BITSTREAM_ERROR:
    case VP8_STATUS_NOT_ENOUGH_DATA:
      return Status::Invalid;
    case VP8_STATUS_UNSUPPORTED_FEATURE:
      return Status::Unsupported;
    case VP8_STATUS_SUSPENDED:
    case VP8_STATUS_USER_ABORT:
    default:
      return Status::Invalid;
  }
}

// Enforce the pixel ceilings for one bitstream (a still image, or one
// animation frame fragment). format is WebPBitstreamFeatures.format.
Status checkCaps(int width, int height, bool hasAlpha, int format) {
  if (width <= 0 || height <= 0) return Status::Invalid;
  const int64_t pixels = static_cast<int64_t>(width) * height;
  if (pixels > MAX_PIXELS) return Status::TooLarge;
  // format 0 (undefined/mixed) is treated as lossless: the stricter cap is
  // the safe assumption for the internal frame allocation.
  if (format != 1 && pixels > MAX_LOSSLESS_PIXELS) return Status::TooLarge;
  if (hasAlpha && pixels > MAX_ALPHA_PIXELS) return Status::TooLarge;
  return Status::Ok;
}

struct Rect {
  int left;
  int top;
  int width;
  int height;
};

Rect intersectRect(const Rect& a, const Rect& b) {
  // int64 edges: crafted animation frame offsets/sizes can approach INT_MAX,
  // so left + width must not be computed in 32-bit.
  const int64_t left = std::max<int64_t>(a.left, b.left);
  const int64_t top = std::max<int64_t>(a.top, b.top);
  const int64_t right =
      std::min<int64_t>(static_cast<int64_t>(a.left) + a.width, static_cast<int64_t>(b.left) + b.width);
  const int64_t bottom =
      std::min<int64_t>(static_cast<int64_t>(a.top) + a.height, static_cast<int64_t>(b.top) + b.height);
  return {static_cast<int>(left), static_cast<int>(top), static_cast<int>(std::max<int64_t>(0, right - left)),
          static_cast<int>(std::max<int64_t>(0, bottom - top))};
}

// Decode one still bitstream (or animation frame fragment) into the RGBA
// scratch at exactly outWidth x outHeight, applying crop first.
Status decodeFragment(const uint8_t* data, size_t size, const Rect& crop, int outWidth, int outHeight, bool fast,
                      uint8_t* rgbaScratch) {
  WebPDecoderConfig config;
  if (!WebPInitDecoderConfig(&config)) return Status::Unsupported;
  if (WebPGetFeatures(data, size, &config.input) != VP8_STATUS_OK) return Status::Invalid;
  const Status caps =
      checkCaps(config.input.width, config.input.height, config.input.has_alpha != 0, config.input.format);
  if (caps != Status::Ok) return caps;

  config.options.bypass_filtering = fast ? 1 : 0;
  config.options.no_fancy_upsampling = fast ? 1 : 0;
  config.options.dithering_strength = fast ? 0 : 50;
  config.options.alpha_dithering_strength = 0;
  config.options.use_threads = 0;
  if (crop.width > 0 && crop.height > 0 &&
      (crop.left != 0 || crop.top != 0 || crop.width != config.input.width || crop.height != config.input.height)) {
    config.options.use_cropping = 1;
    config.options.crop_left = crop.left;  // libwebp snaps left/top to even
    config.options.crop_top = crop.top;
    config.options.crop_width = crop.width;
    config.options.crop_height = crop.height;
  }
  config.options.use_scaling = 1;
  config.options.scaled_width = outWidth;
  config.options.scaled_height = outHeight;

  config.output.colorspace = MODE_RGBA;
  config.output.is_external_memory = 1;
  config.output.u.RGBA.rgba = rgbaScratch;
  config.output.u.RGBA.stride = outWidth * 4;
  config.output.u.RGBA.size = static_cast<size_t>(outWidth) * outHeight * 4;

  const VP8StatusCode code = WebPDecode(data, size, &config);
  WebPFreeDecBuffer(&config.output);  // external memory: resets, does not free
  return statusFromVp8(code);
}

}  // namespace

bool probe(const uint8_t* data, size_t size, Info& info) {
  info = Info{};
  if (!data || size == 0) return false;
  WebPBitstreamFeatures features;
  if (WebPGetFeatures(data, size, &features) != VP8_STATUS_OK) return false;
  info.width = features.width;
  info.height = features.height;
  info.hasAlpha = features.has_alpha != 0;
  info.lossless = features.format == 2;
  info.animated = features.has_animation != 0;
  return info.width > 0 && info.height > 0;
}

Status decodeToGrayRows(const uint8_t* data, size_t size, const Crop& crop, int dstWidth, int dstHeight, bool wantAlpha,
                        bool fast, RowSink sink, void* sinkContext, uint8_t* rgbaScratch, size_t rgbaScratchBytes) {
  if (!data || size == 0 || !sink || !rgbaScratch) return Status::Invalid;
  if (size > MAX_FILE_BYTES) return Status::TooLarge;
  if (dstWidth <= 0 || dstHeight <= 0) return Status::Invalid;
  if (rgbaScratchBytes < static_cast<size_t>(dstWidth) * dstHeight * 4) return Status::OutOfMemory;

  Info info;
  if (!probe(data, size, info)) return Status::Invalid;
  if (static_cast<int64_t>(info.width) * info.height > MAX_PIXELS) return Status::TooLarge;

  // Visible canvas region after the caller's crop.
  Rect visible{0, 0, info.width, info.height};
  if (crop.width > 0 && crop.height > 0) {
    visible = intersectRect(visible, {crop.left, crop.top, crop.width, crop.height});
    if (visible.width <= 0 || visible.height <= 0) return Status::Invalid;
  }

  // The fragment to decode and where it lands in the output. Stills fill the
  // whole output; an animation's first frame may cover only part of the
  // canvas, leaving the rest white (or transparent when wantAlpha).
  const uint8_t* fragment = data;
  size_t fragmentSize = size;
  Rect fragmentCrop{visible.left, visible.top, visible.width, visible.height};
  Rect placement{0, 0, dstWidth, dstHeight};

  WebPDemuxer* demux = nullptr;
  WebPIterator iter;
  bool haveIter = false;
  if (info.animated) {
    WebPData webpData{data, size};
    demux = WebPDemux(&webpData);
    if (!demux) return Status::Invalid;
    if (!WebPDemuxGetFrame(demux, 1, &iter)) {
      WebPDemuxDelete(demux);
      return Status::Invalid;
    }
    haveIter = true;
    const Rect frame{iter.x_offset, iter.y_offset, iter.width, iter.height};
    const Rect overlap = intersectRect(frame, visible);
    if (overlap.width <= 0 || overlap.height <= 0) {
      // First frame outside the visible region: emit only the canvas
      // background (white, or transparent when wantAlpha) via the row loop.
      placement = {0, 0, 0, 0};
    } else {
      fragment = iter.fragment.bytes;
      fragmentSize = iter.fragment.size;
      fragmentCrop = {overlap.left - frame.left, overlap.top - frame.top, overlap.width, overlap.height};
      // Map the overlap from canvas coordinates into output coordinates.
      // int64 products: a very wide/short canvas (e.g. 8,000,000x1, within
      // the pixel cap) overflows 32-bit here and could place the frame at a
      // negative output offset, writing before the row buffer.
      const int outLeft =
          static_cast<int>(static_cast<int64_t>(overlap.left - visible.left) * dstWidth / visible.width);
      const int outTop = static_cast<int>(static_cast<int64_t>(overlap.top - visible.top) * dstHeight / visible.height);
      const int outRight = static_cast<int>(static_cast<int64_t>(overlap.left - visible.left + overlap.width) *
                                            dstWidth / visible.width);
      const int outBottom = static_cast<int>(static_cast<int64_t>(overlap.top - visible.top + overlap.height) *
                                             dstHeight / visible.height);
      placement = {outLeft, outTop, std::max(1, outRight - outLeft), std::max(1, outBottom - outTop)};
      if (placement.left + placement.width > dstWidth) placement.width = dstWidth - placement.left;
      if (placement.top + placement.height > dstHeight) placement.height = dstHeight - placement.top;
    }
  }

  // Decode into the top-left of the scratch at placement size; rows are
  // expanded into full-width gray rows below.
  const Status decoded =
      placement.width > 0 && placement.height > 0
          ? decodeFragment(fragment, fragmentSize, fragmentCrop, placement.width, placement.height, fast, rgbaScratch)
          : Status::Ok;  // background-only output, nothing to decode
  if (haveIter) WebPDemuxReleaseIterator(&iter);
  if (demux) WebPDemuxDelete(demux);
  if (decoded != Status::Ok) return decoded;

  auto grayRow = std::unique_ptr<uint8_t[]>(new (std::nothrow) uint8_t[dstWidth]);
  auto alphaRow = wantAlpha ? std::unique_ptr<uint8_t[]>(new (std::nothrow) uint8_t[dstWidth]) : nullptr;
  if (!grayRow || (wantAlpha && !alphaRow)) return Status::OutOfMemory;

  for (int y = 0; y < dstHeight; ++y) {
    memset(grayRow.get(), 255, dstWidth);
    if (alphaRow) memset(alphaRow.get(), 0, dstWidth);
    const int fragY = y - placement.top;
    if (fragY >= 0 && fragY < placement.height) {
      const uint8_t* rgba = rgbaScratch + static_cast<size_t>(fragY) * placement.width * 4;
      for (int x = 0; x < placement.width; ++x) {
        const uint8_t* pixel = rgba + static_cast<size_t>(x) * 4;
        const int gray = (pixel[0] * 77 + pixel[1] * 150 + pixel[2] * 29) >> 8;
        const int alpha = pixel[3];
        const int outX = placement.left + x;
        if (wantAlpha) {
          grayRow[outX] = static_cast<uint8_t>(gray);
          alphaRow[outX] = static_cast<uint8_t>(alpha);
        } else {
          grayRow[outX] = static_cast<uint8_t>((gray * alpha + 255 * (255 - alpha)) / 255);
        }
      }
    }
    if (!sink(sinkContext, y, grayRow.get(), alphaRow ? alphaRow.get() : nullptr)) return Status::SinkFailed;
  }
  return Status::Ok;
}

const char* statusName(Status status) {
  switch (status) {
    case Status::Ok:
      return "ok";
    case Status::Invalid:
      return "invalid";
    case Status::TooLarge:
      return "too-large";
    case Status::OutOfMemory:
      return "out-of-memory";
    case Status::Unsupported:
      return "unsupported";
    case Status::SinkFailed:
      return "sink-failed";
  }
  return "unknown";
}

}  // namespace WebpSupport

#endif  // CROSSPOINT_WEBP
