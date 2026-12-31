#pragma once

#include <cstddef>
#include <cstdint>

// WebP decoding (vendored libwebp, lib/libwebp) is a PSRAM-boards-only
// feature, like runtime TTF fonts (see VectorFontSupport.h). libwebp decodes
// into a caller-sized output buffer and its lossless/alpha paths keep
// full-size internal planes, which cannot fit the ESP32-C3's ~380KB of
// internal DRAM next to the reader; the decoder's flash also rides along.
// Gating on BOARD_HAS_PSRAM (from the board definition or platformio.ini)
// compiles the whole path out: libwebp never links and .webp files stay
// invisible to the image factory and cover generation on those boards.
#ifdef BOARD_HAS_PSRAM
#define CROSSPOINT_WEBP 1
#else
#define CROSSPOINT_WEBP 0
#endif

namespace WebpSupport {

// Compressed-input ceiling. The whole file is held in PSRAM while decoding,
// so this bounds that allocation; it matches the GIF cover limit.
constexpr size_t MAX_FILE_BYTES = 16 * 1024 * 1024;
// Source-pixel ceilings, enforced before decoding. MAX_PIXELS matches the
// shared image-decoder cap (decode time bound). The stricter caps bound
// libwebp's internal planes, which scale with source area even when the
// output is scaled down: lossless (VP8L) keeps a full-size ARGB frame
// (4 bytes/px), and a lossy alpha plane is 1 byte/px before filtering.
constexpr int64_t MAX_PIXELS = 8388608;           // 8 MP
constexpr int64_t MAX_LOSSLESS_PIXELS = 1048576;  // 1 MP -> 4 MB internal frame
constexpr int64_t MAX_ALPHA_PIXELS = 4194304;     // 4 MP -> 4 MB alpha plane

struct Info {
  int width = 0;
  int height = 0;
  bool hasAlpha = false;
  bool lossless = false;
  bool animated = false;
};

enum class Status : uint8_t {
  Ok,
  Invalid,      // not a WebP stream, or truncated/corrupt
  TooLarge,     // a pixel/file ceiling above was exceeded
  OutOfMemory,  // decoder or scratch allocation failed
  Unsupported,  // valid WebP feature this decoder path does not handle
  SinkFailed,   // the row sink returned false
};

// Header probe only; reads the RIFF/VP8X/VP8/VP8L headers via libwebp.
// Returns false for non-WebP or truncated input. Does not enforce caps.
bool probe(const uint8_t* data, size_t size, Info& info);

// Source rectangle to decode; width/height of 0 mean the full canvas.
struct Crop {
  int left = 0;
  int top = 0;
  int width = 0;
  int height = 0;
};

// Called once per output row, top to bottom, dstWidth gray bytes. When
// wantAlpha was set, alphaRow holds the matching alpha bytes and grayRow is
// the un-composited gray; otherwise alphaRow is nullptr and grayRow is
// composited against white. Return false to abort.
using RowSink = bool (*)(void* context, int y, const uint8_t* grayRow, const uint8_t* alphaRow);

// Decode (animated input: first frame, placed on a white canvas) scaled to
// exactly dstWidth x dstHeight, emitting grayscale rows to the sink.
// rgbaScratch must hold dstWidth*dstHeight*4 bytes (the scaled RGBA output);
// on device the caller allocates it in PSRAM. fast trades quality for speed
// (no fancy upsampling, no loop filtering, no dithering).
Status decodeToGrayRows(const uint8_t* data, size_t size, const Crop& crop, int dstWidth, int dstHeight, bool wantAlpha,
                        bool fast, RowSink sink, void* sinkContext, uint8_t* rgbaScratch, size_t rgbaScratchBytes);

const char* statusName(Status status);

}  // namespace WebpSupport
