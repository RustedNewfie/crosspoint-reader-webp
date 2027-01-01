#pragma once

#include <HalMemory.h>
#include <HalStorage.h>
#include <Logging.h>

#include <cstddef>
#include <cstdint>
#include <string>

#include "WebpSupport.h"

#if CROSSPOINT_WEBP
namespace WebpSupport {

// libwebp decodes from a memory buffer, so the compressed file is read whole
// into PSRAM (bounded by MAX_FILE_BYTES). Returns null on any failure.
inline HalMemory::PsramBuffer readFileToPsram(HalFile& file, size_t& size) {
  size = 0;
  if (!file.seek(0)) {
    LOG_ERR("WEBP", "Failed to seek to start of WebP file");
    return nullptr;
  }
  const size_t fileSize = file.size();
  if (fileSize == 0 || fileSize > MAX_FILE_BYTES) {
    LOG_ERR("WEBP", "WebP file size %u outside 1..%u", static_cast<unsigned>(fileSize),
            static_cast<unsigned>(MAX_FILE_BYTES));
    return nullptr;
  }
  auto buffer = HalMemory::allocatePsram(fileSize);
  if (!buffer) {
    LOG_ERR("WEBP", "OOM: WebP input buffer (%u bytes PSRAM)", static_cast<unsigned>(fileSize));
    return nullptr;
  }
  size_t done = 0;
  while (done < fileSize) {
    const int read = file.read(buffer.get() + done, fileSize - done);
    if (read <= 0) {
      LOG_ERR("WEBP", "Short read on WebP file at %u of %u", static_cast<unsigned>(done),
              static_cast<unsigned>(fileSize));
      return nullptr;
    }
    done += static_cast<size_t>(read);
  }
  size = fileSize;
  return buffer;
}

inline HalMemory::PsramBuffer readPathToPsram(const std::string& path, size_t& size) {
  size = 0;
  HalFile file;
  if (!Storage.openFileForRead("WEBP", path, file)) {
    LOG_ERR("WEBP", "Failed to open WebP file: %s", path.c_str());
    return nullptr;
  }
  auto buffer = readFileToPsram(file, size);
  file.close();
  return buffer;
}

}  // namespace WebpSupport
#endif  // CROSSPOINT_WEBP
