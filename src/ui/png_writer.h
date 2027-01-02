#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace cobalt::ui {

// Self-contained RGB PNG encoder (CRC32 + Adler32 + stored-DEFLATE zlib stream)
// so bug-report and session-bookmark captures require no external image library.
std::vector<uint8_t> EncodeRgbPng(const uint8_t* pixels, uint32_t width, uint32_t height,
                                  size_t stride, uint32_t bytes_per_pixel);

bool WriteRgbPngFile(const std::filesystem::path& path, const uint8_t* pixels, uint32_t width,
                     uint32_t height, size_t stride, uint32_t bytes_per_pixel);

}  // namespace cobalt::ui
