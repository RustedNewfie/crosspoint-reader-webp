#include <WebpSupport.h>
#include <gtest/gtest.h>

#include <cstring>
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
