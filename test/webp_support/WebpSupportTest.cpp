#include <WebpSupport.h>
#include <gtest/gtest.h>

#include <cstring>
#include <utility>
#include <vector>

#include "WebpFixtures.h"

namespace {

struct SinkContext {
  int width = 0;
  int height = 0;
  bool wantAlpha = false;
  std::vector<uint8_t> gray;
  std::vector<uint8_t> alpha;
};

bool sink(void* context, int y, const uint8_t* grayRow, const uint8_t* alphaRow) {
  auto& ctx = *static_cast<SinkContext*>(context);
  memcpy(&ctx.gray[static_cast<size_t>(y) * ctx.width], grayRow, ctx.width);
  if (ctx.wantAlpha && alphaRow) {
    memcpy(&ctx.alpha[static_cast<size_t>(y) * ctx.width], alphaRow, ctx.width);
  }
  return true;
}

WebpSupport::Status decode(const uint8_t* data, size_t size, int dstWidth, int dstHeight, bool wantAlpha,
                           SinkContext& ctx, WebpSupport::Crop crop = {}) {
  ctx.width = dstWidth;
  ctx.height = dstHeight;
  ctx.wantAlpha = wantAlpha;
  ctx.gray.assign(static_cast<size_t>(dstWidth) * dstHeight, 0);
  ctx.alpha.assign(static_cast<size_t>(dstWidth) * dstHeight, 0);
  std::vector<uint8_t> scratch(static_cast<size_t>(dstWidth) * dstHeight * 4);
  return WebpSupport::decodeToGrayRows(data, size, crop, dstWidth, dstHeight, wantAlpha, false, sink, &ctx,
                                       scratch.data(), scratch.size());
}

}  // namespace

TEST(WebpSupport, ProbesLossyGradient) {
  WebpSupport::Info info;
  ASSERT_TRUE(WebpSupport::probe(kLossyGradient, kLossyGradientSize, info));
  EXPECT_EQ(info.width, 320);
  EXPECT_EQ(info.height, 240);
  EXPECT_FALSE(info.lossless);
  EXPECT_FALSE(info.animated);
  EXPECT_FALSE(info.hasAlpha);
}

TEST(WebpSupport, DecodesLossyScaled) {
  SinkContext ctx;
  ASSERT_EQ(decode(kLossyGradient, kLossyGradientSize, 160, 120, false, ctx), WebpSupport::Status::Ok);
  EXPECT_LT(ctx.gray[0], ctx.gray[119 * 160 + 159]);
}

TEST(WebpSupport, DecodesLosslessExactly) {
  WebpSupport::Info info;
  ASSERT_TRUE(WebpSupport::probe(kLosslessGradient, kLosslessGradientSize, info));
  EXPECT_TRUE(info.lossless);
  SinkContext ctx;
  ASSERT_EQ(decode(kLosslessGradient, kLosslessGradientSize, 320, 240, false, ctx), WebpSupport::Status::Ok);
  // Pixel (0,0) is RGB (0,0,128): gray = (29*128)>>8 = 14.
  EXPECT_EQ(ctx.gray[0], 14);
}

TEST(WebpSupport, CompositesAlphaOnWhite) {
  WebpSupport::Info info;
  ASSERT_TRUE(WebpSupport::probe(kAlphaLossless, kAlphaLosslessSize, info));
  EXPECT_TRUE(info.hasAlpha);
  SinkContext ctx;
  ASSERT_EQ(decode(kAlphaLossless, kAlphaLosslessSize, 100, 80, false, ctx), WebpSupport::Status::Ok);
  EXPECT_EQ(ctx.gray[40 * 100 + 10], 0);    // opaque black half
  EXPECT_EQ(ctx.gray[40 * 100 + 90], 255);  // transparent half over white
}

TEST(WebpSupport, PreservesAlphaWhenAsked) {
  SinkContext ctx;
  ASSERT_EQ(decode(kAlphaLossless, kAlphaLosslessSize, 100, 80, true, ctx), WebpSupport::Status::Ok);
  EXPECT_EQ(ctx.alpha[40 * 100 + 10], 255);
  EXPECT_EQ(ctx.alpha[40 * 100 + 90], 0);
}

TEST(WebpSupport, DecodesLossyAlpha) {
  SinkContext ctx;
  ASSERT_EQ(decode(kAlphaLossy, kAlphaLossySize, 50, 40, false, ctx), WebpSupport::Status::Ok);
  EXPECT_LT(ctx.gray[20 * 50 + 5], 40);
  EXPECT_GT(ctx.gray[20 * 50 + 45], 215);
}

TEST(WebpSupport, AnimatedUsesFirstFrame) {
  WebpSupport::Info info;
  ASSERT_TRUE(WebpSupport::probe(kAnimated, kAnimatedSize, info));
  EXPECT_TRUE(info.animated);
  EXPECT_EQ(info.width, 64);
  EXPECT_EQ(info.height, 48);
  SinkContext ctx;
  ASSERT_EQ(decode(kAnimated, kAnimatedSize, 64, 48, false, ctx), WebpSupport::Status::Ok);
  EXPECT_LT(ctx.gray[24 * 64 + 32], 40);  // first frame is black, second white
}

TEST(WebpSupport, RejectsOversizedLossless) {
  // 1600x1200 lossless exceeds the 1 MP lossless ceiling (full-size internal
  // ARGB frame), even though the output would be scaled down.
  SinkContext ctx;
  EXPECT_EQ(decode(kBigLossless, kBigLosslessSize, 100, 75, false, ctx), WebpSupport::Status::TooLarge);
}

TEST(WebpSupport, RejectsCorruptAndForeignInput) {
  const uint8_t corrupt[] = {'R', 'I', 'F', 'F', 0x10, 0, 0, 0, 'W', 'E', 'B', 'P', 'V', 'P', '8', ' ',
                             0,   0,   0,   0,   0,    0, 0, 0, 0,   0,   0,   0,   0,   0,   0,   0};
  SinkContext ctx;
  EXPECT_NE(decode(corrupt, sizeof(corrupt), 10, 10, false, ctx), WebpSupport::Status::Ok);
  const uint8_t foreign[] = "hello world, not an image at all......";
  WebpSupport::Info info;
  EXPECT_FALSE(WebpSupport::probe(foreign, sizeof(foreign) - 1, info));
  EXPECT_EQ(decode(foreign, sizeof(foreign) - 1, 10, 10, false, ctx), WebpSupport::Status::Invalid);
  EXPECT_NE(decode(kLossyGradient, kLossyGradientSize / 2, 160, 120, false, ctx), WebpSupport::Status::Ok);
}

TEST(WebpSupport, DecodesCenterCrop) {
  SinkContext ctx;
  EXPECT_EQ(decode(kLossyGradient, kLossyGradientSize, 80, 60, false, ctx, WebpSupport::Crop{80, 60, 160, 120}),
            WebpSupport::Status::Ok);
}

TEST(WebpSupport, OnePixelWideEnlargedVerticallyKeepsPixel) {
  // Regression: libwebp rescaler fy_scale truncated to 0 for x_add == 1,
  // exporting gray and alpha as 0. Pixel (0,0) of the lossless gradient is
  // RGB (0,0,128): gray 14, alpha 255.
  for (const auto [dstWidth, dstHeight] : {std::pair{1, 2}, std::pair{2, 2}}) {
    SinkContext ctx;
    ASSERT_EQ(
        decode(kLosslessGradient, kLosslessGradientSize, dstWidth, dstHeight, true, ctx, WebpSupport::Crop{0, 0, 1, 1}),
        WebpSupport::Status::Ok);
    for (size_t i = 0; i < ctx.gray.size(); ++i) {
      EXPECT_EQ(ctx.gray[i], 14) << dstWidth << "x" << dstHeight << " pixel " << i;
      EXPECT_EQ(ctx.alpha[i], 255) << dstWidth << "x" << dstHeight << " pixel " << i;
    }
  }
}

namespace {

// Minimal animated WebP built in code: VP8X canvas + ANIM + one ANMF frame
// whose fragment is a real 16x1 black lossless image. Canvas/frame geometry
// is caller-chosen, as in a crafted file; the fragment dimensions must match
// the ANMF rect for libwebp's demuxer to accept it.
std::vector<uint8_t> animatedWithGeometry(int canvasWidth, int canvasHeight, int frameX, int frameY) {
  // VP8L chunk of a 16x1 black lossless image (generated with Pillow).
  static constexpr uint8_t kFragment[] = {0x56, 0x50, 0x38, 0x4C, 0x0E, 0x00, 0x00, 0x00, 0x2F, 0x0F, 0x00,
                                          0x00, 0x00, 0x07, 0x10, 0x11, 0xFD, 0x0F, 0x44, 0x44, 0xFF, 0x03};
  std::vector<uint8_t> bytes;
  auto put32 = [&bytes](uint32_t v) {
    for (int i = 0; i < 4; ++i) bytes.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
  };
  auto put24 = [&bytes](int v) {
    for (int i = 0; i < 3; ++i) bytes.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
  };
  auto tag = [&bytes](const char* t) { bytes.insert(bytes.end(), t, t + 4); };
  tag("RIFF");
  put32(0);  // patched below
  tag("WEBP");
  tag("VP8X");
  put32(10);
  bytes.push_back(0x02);  // animation flag
  bytes.insert(bytes.end(), {0, 0, 0});
  put24(canvasWidth - 1);
  put24(canvasHeight - 1);
  tag("ANIM");
  put32(6);
  bytes.insert(bytes.end(), {0, 0, 0, 0, 0, 0});  // background + loop count
  tag("ANMF");
  put32(16 + sizeof(kFragment));
  put24(frameX / 2);
  put24(frameY / 2);
  put24(16 - 1);
  put24(1 - 1);
  put24(100);          // duration ms
  bytes.push_back(0);  // flags
  bytes.insert(bytes.end(), kFragment, kFragment + sizeof(kFragment));
  const uint32_t riffSize = static_cast<uint32_t>(bytes.size() - 8);
  for (int i = 0; i < 4; ++i) bytes[4 + i] = static_cast<uint8_t>((riffSize >> (8 * i)) & 0xFF);
  return bytes;
}

}  // namespace

TEST(WebpSupport, AnimatedWideCanvasOffsetFrameStaysInBounds) {
  // Regression: placement mapping overflowed 32-bit int for a wide/short
  // canvas (8,000,000x1 passes the pixel cap; frame at x=6,000,000 mapped
  // to a negative output offset and wrote before the row buffer).
  const auto bytes = animatedWithGeometry(8000000, 1, 6000000, 0);
  SinkContext ctx;
  const auto status = decode(bytes.data(), bytes.size(), 480, 1, false, ctx);
  ASSERT_EQ(status, WebpSupport::Status::Ok) << WebpSupport::statusName(status);
  EXPECT_EQ(ctx.gray[0], 255);    // canvas background
  EXPECT_LT(ctx.gray[360], 40);   // black first frame at 6000000/8000000*480
  EXPECT_EQ(ctx.gray[479], 255);  // canvas background
}

TEST(WebpSupport, AnimatedFrameOutsideCropRendersBackground) {
  // First frame (16x1 at top-left of a 1000x1000 canvas) is excluded by
  // the crop: output is the white canvas background, not an error.
  const auto bytes = animatedWithGeometry(1000, 1000, 0, 0);
  SinkContext ctx;
  ASSERT_EQ(decode(bytes.data(), bytes.size(), 60, 80, false, ctx, WebpSupport::Crop{125, 0, 750, 1000}),
            WebpSupport::Status::Ok);
  for (const uint8_t gray : ctx.gray) EXPECT_EQ(gray, 255);
}
