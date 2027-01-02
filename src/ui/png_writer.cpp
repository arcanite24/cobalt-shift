#include "ui/png_writer.h"

#include <algorithm>
#include <cstring>
#include <fstream>

namespace cobalt::ui {
namespace {

uint32_t Crc32Update(uint32_t crc, const uint8_t* data, size_t len) {
  static uint32_t table[256]{};
  static bool init = false;
  if (!init) {
    for (uint32_t i = 0u; i < 256u; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) {
        c = (c & 1u) ? (0xEDB88320u ^ (c >> 1u)) : (c >> 1u);
      }
      table[i] = c;
    }
    init = true;
  }
  uint32_t c = crc;
  for (size_t i = 0u; i < len; ++i) {
    c = table[(c ^ data[i]) & 0xFFu] ^ (c >> 8u);
  }
  return c;
}

uint32_t Adler32(const uint8_t* data, size_t len) {
  uint32_t s1 = 1u;
  uint32_t s2 = 0u;
  constexpr uint32_t kMod = 65521u;
  size_t i = 0u;
  while (i < len) {
    const size_t chunk = std::min<size_t>(5552u, len - i);
    for (size_t k = 0u; k < chunk; ++k) {
      s1 += data[i + k];
      s2 += s1;
    }
    s1 %= kMod;
    s2 %= kMod;
    i += chunk;
  }
  return (s2 << 16u) | s1;
}

void AppendBe32(std::vector<uint8_t>& out, uint32_t v) {
  out.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
  out.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
  out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
  out.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void AppendLe16(std::vector<uint8_t>& out, uint16_t v) {
  out.push_back(static_cast<uint8_t>(v & 0xFFu));
  out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
}

void AppendChunk(std::vector<uint8_t>& out, const char type[4], const uint8_t* data, size_t len) {
  AppendBe32(out, static_cast<uint32_t>(len));
  const size_t type_pos = out.size();
  out.insert(out.end(), type, type + 4);
  if (len > 0u) {
    out.insert(out.end(), data, data + len);
  }
  uint32_t crc = 0xFFFFFFFFu;
  crc = Crc32Update(crc, out.data() + type_pos, 4u + len);
  crc ^= 0xFFFFFFFFu;
  AppendBe32(out, crc);
}

std::vector<uint8_t> BuildStoredZlib(const uint8_t* raw, size_t len) {
  std::vector<uint8_t> z;
  z.reserve(len + (len / 65535u + 1u) * 5u + 8u);
  z.push_back(0x78u);  // CM=8 (DEFLATE), CINFO=7 (32K window)
  z.push_back(0x01u);  // FCHECK for 0x7801 (divisible by 31)
  size_t off = 0u;
  do {
    const size_t block = std::min<size_t>(65535u, len - off);
    const bool final_block = (off + block >= len);
    z.push_back(final_block ? 0x01u : 0x00u);
    const uint16_t n = static_cast<uint16_t>(block);
    const uint16_t nn = static_cast<uint16_t>(~n);
    AppendLe16(z, n);
    AppendLe16(z, nn);
    if (block > 0u) {
      z.insert(z.end(), raw + off, raw + off + block);
    }
    off += block;
  } while (off < len);
  AppendBe32(z, Adler32(raw, len));
  return z;
}

}  // namespace

std::vector<uint8_t> EncodeRgbPng(const uint8_t* pixels, uint32_t width, uint32_t height,
                                  size_t stride, uint32_t bytes_per_pixel) {
  if (!pixels || width == 0u || height == 0u || bytes_per_pixel < 3u ||
      stride < static_cast<size_t>(width) * bytes_per_pixel) {
    return {};
  }
  const size_t row_bytes = 1u + static_cast<size_t>(width) * 3u;
  std::vector<uint8_t> raw(row_bytes * height);
  for (uint32_t y = 0u; y < height; ++y) {
    const uint8_t* src = pixels + static_cast<size_t>(y) * stride;
    uint8_t* dst = raw.data() + static_cast<size_t>(y) * row_bytes;
    dst[0] = 0u;  // Filter type: None
    if (bytes_per_pixel == 3u) {
      std::memcpy(dst + 1u, src, static_cast<size_t>(width) * 3u);
    } else {
      for (uint32_t x = 0u; x < width; ++x) {
        dst[1u + x * 3u + 0u] = src[x * bytes_per_pixel + 0u];
        dst[1u + x * 3u + 1u] = src[x * bytes_per_pixel + 1u];
        dst[1u + x * 3u + 2u] = src[x * bytes_per_pixel + 2u];
      }
    }
  }

  std::vector<uint8_t> out;
  const uint8_t sig[8] = {0x89u, 'P', 'N', 'G', '\r', '\n', 0x1Au, '\n'};
  out.insert(out.end(), sig, sig + 8);

  std::vector<uint8_t> ihdr;
  ihdr.reserve(13u);
  AppendBe32(ihdr, width);
  AppendBe32(ihdr, height);
  ihdr.push_back(8u);  // bit depth
  ihdr.push_back(2u);  // color type: RGB
  ihdr.push_back(0u);  // compression
  ihdr.push_back(0u);  // filter
  ihdr.push_back(0u);  // interlace
  AppendChunk(out, "IHDR", ihdr.data(), ihdr.size());

  const std::vector<uint8_t> z = BuildStoredZlib(raw.data(), raw.size());
  AppendChunk(out, "IDAT", z.data(), z.size());
  AppendChunk(out, "IEND", nullptr, 0u);
  return out;
}

bool WriteRgbPngFile(const std::filesystem::path& path, const uint8_t* pixels, uint32_t width,
                     uint32_t height, size_t stride, uint32_t bytes_per_pixel) {
  const auto bytes = EncodeRgbPng(pixels, width, height, stride, bytes_per_pixel);
  if (bytes.empty()) return false;
  std::error_code ec;
  if (path.has_parent_path()) {
    std::filesystem::create_directories(path.parent_path(), ec);
  }
  std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
  if (!ofs.is_open()) return false;
  ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  return ofs.good();
}

}  // namespace cobalt::ui
