#pragma once

#include <HalStorage.h>
#include <WebpSupport.h>

class Print;

#if CROSSPOINT_WEBP
class WebpToBmpConverter {
  static bool webpFileToBmpStreamInternal(HalFile& webpFile, Print& bmpOut, int targetWidth, int targetHeight,
                                          bool oneBit, bool crop, bool originalThresholds, bool gray8 = false);

 public:
  static bool webpFileToBmpStream(HalFile& webpFile, Print& bmpOut, bool crop = true, bool originalThresholds = false);
  static bool webpFileTo1BitBmpStreamWithSize(HalFile& webpFile, Print& bmpOut, int targetMaxWidth,
                                              int targetMaxHeight);
  // The 8-bit grayscale twin of webpFileToBmpStream: same size and crop
  // geometry, no dithering. Backs the gray-UI sleep-screen cover copy.
  static bool webpFileToGray8BmpStream(HalFile& webpFile, Print& bmpOut, bool crop = true);
};
#endif  // CROSSPOINT_WEBP
