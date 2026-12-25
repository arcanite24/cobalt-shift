#include "native_renderer/shader_capture.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#include <fmt/format.h>
#include <rex/system/interfaces/graphics.h>

#include "diagnostics.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

constexpr size_t kMaximumEntries = 65'535;
constexpr size_t kMaximumBytecodeBytes = 16 * 1024 * 1024;
constexpr size_t kMaximumCaptureBytes = 512 * 1024 * 1024;
constexpr size_t kMaximumBindings = 255;

constexpr uint32_t kBackendD3D12 = 1;
constexpr uint32_t kBackendVulkan = 2;

struct CaptureConfig {
  uint32_t translator_version = 0;
  uint32_t backend = 0;
  uint32_t device_features = 0;
  bool bindless_resources = false;
  bool edram_rov = false;
  bool gamma_render_target_as_unorm8 = false;
  bool msaa_2x = false;
  uint32_t draw_resolution_scale_x = 1;
  uint32_t draw_resolution_scale_y = 1;

  bool operator==(const CaptureConfig&) const = default;
};

struct CaptureEntry {
  rex::system::GraphicsShaderStage stage{};
  uint64_t guest_hash = 0;
  uint64_t specialization_mask = 0;
  size_t bytecode_size = 0;
  std::array<std::byte, 32> digest{};
  uint64_t bytecode_offset = 0;
  std::vector<rex::system::GraphicsShaderTextureBinding> texture_bindings;
  std::vector<rex::system::GraphicsShaderSamplerBinding> sampler_bindings;
  uint32_t used_texture_mask = 0;
};

using CaptureIdentity = std::tuple<rex::system::GraphicsShaderStage, uint64_t, uint64_t>;

struct CaptureState {
  std::mutex mutex;
  std::filesystem::path root;
  std::vector<CaptureEntry> entries;
  std::set<CaptureIdentity> identities;
  std::ofstream bytecode_file;
  size_t bytecode_bytes = 0;
  size_t duplicate_callbacks = 0;
  size_t rejected_callbacks = 0;
  CaptureConfig config{};
  bool has_config = false;
  bool active = false;
};

CaptureState g_capture;

// Clean-room portable SHA-256 (FIPS 180-4) for shader pack manifest integrity.
bool ComputeSha256(std::span<const std::byte> source, std::array<std::byte, 32>* digest) {
  if (!digest) return false;
  static constexpr uint32_t kRound[64] = {
      0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
      0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
      0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
      0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
      0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
      0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
      0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
      0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
      0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
      0xc67178f2u};
  auto rotr = [](uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); };
  uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                   0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};

  const uint64_t bit_len = uint64_t(source.size()) * 8ull;
  auto process_block = [&](const uint8_t blk[64]) {
    uint32_t w[64]{};
    for (int i = 0; i < 16; ++i) {
      w[i] = (uint32_t(blk[i * 4]) << 24) | (uint32_t(blk[i * 4 + 1]) << 16) |
             (uint32_t(blk[i * 4 + 2]) << 8) | uint32_t(blk[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
      const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    for (int i = 0; i < 64; ++i) {
      const uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      const uint32_t ch = (e & f) ^ (~e & g);
      const uint32_t t1 = k + s1 + ch + kRound[i] + w[i];
      const uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const uint32_t t2 = s0 + maj;
      k = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += k;
  };

  const uint8_t* ptr = reinterpret_cast<const uint8_t*>(source.data());
  size_t remaining = source.size();
  while (remaining >= 64u) {
    process_block(ptr);
    ptr += 64u;
    remaining -= 64u;
  }
  uint8_t tail[128]{};
  if (remaining > 0u) std::memcpy(tail, ptr, remaining);
  tail[remaining] = 0x80u;
  const size_t pad_blocks = (remaining >= 56u) ? 2u : 1u;
  const size_t len_ofs = pad_blocks * 64u - 8u;
  for (int i = 0; i < 8; ++i) {
    tail[len_ofs + size_t(i)] = uint8_t((bit_len >> (56 - i * 8)) & 0xFFu);
  }
  process_block(tail);
  if (pad_blocks == 2u) process_block(tail + 64u);

  for (int i = 0; i < 8; ++i) {
    (*digest)[size_t(i * 4 + 0)] = std::byte((h[i] >> 24) & 0xFFu);
    (*digest)[size_t(i * 4 + 1)] = std::byte((h[i] >> 16) & 0xFFu);
    (*digest)[size_t(i * 4 + 2)] = std::byte((h[i] >> 8) & 0xFFu);
    (*digest)[size_t(i * 4 + 3)] = std::byte(h[i] & 0xFFu);
  }
  return true;
}

std::string DigestHex(const std::array<std::byte, 32>& digest) {
  std::string result;
  result.reserve(digest.size() * 2);
  for (std::byte value : digest) {
    fmt::format_to(std::back_inserter(result), "{:02x}", std::to_integer<uint8_t>(value));
  }
  return result;
}

bool IsCaptureRoot(const std::filesystem::path& path) {
  if (!path.is_absolute()) return false;
  return std::any_of(path.begin(), path.end(),
                     [](const auto& component) { return component == ".local"; });
}

bool ReplaceFileAtomically(const std::filesystem::path& temporary,
                           const std::filesystem::path& destination) {
#if defined(_WIN32)
  return MoveFileExW(temporary.c_str(), destination.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
  std::error_code ec;
  std::filesystem::rename(temporary, destination, ec);
  return !ec;
#endif
}

bool WriteFileAtomically(const std::filesystem::path& destination,
                         std::span<const std::byte> bytes) {
  std::filesystem::path temporary = destination;
  temporary += ".tmp";
  std::error_code error;
  std::filesystem::remove(temporary, error);
  std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
  if (!output.write(reinterpret_cast<const char*>(bytes.data()),
                    static_cast<std::streamsize>(bytes.size())) ||
      !output.flush()) {
    output.close();
    std::filesystem::remove(temporary, error);
    return false;
  }
  output.close();
  if (!ReplaceFileAtomically(temporary, destination)) {
    std::filesystem::remove(temporary, error);
    return false;
  }
  return true;
}

bool WriteManifestLocked() {
  if (!g_capture.bytecode_file.flush()) return false;
  std::vector<CaptureEntry> entries = g_capture.entries;
  std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
    if (left.stage != right.stage) return left.stage < right.stage;
    if (left.guest_hash != right.guest_hash) return left.guest_hash < right.guest_hash;
    return left.specialization_mask < right.specialization_mask;
  });

  std::string document = fmt::format(
      "{{\n  \"schema\": \"cobalt-shift.native-shader-pack.v3\",\n"
      "  \"backend\": \"{}\",\n"
      "  \"translation\": {{\n"
      "    \"translator_version\": \"{:08X}\",\n"
      "    \"device_features\": {},\n"
      "    \"bindless_resources\": {},\n"
      "    \"edram_rov\": {},\n"
      "    \"gamma_render_target_as_unorm8\": {},\n"
      "    \"msaa_2x\": {},\n"
      "    \"draw_resolution_scale_x\": {},\n"
      "    \"draw_resolution_scale_y\": {}\n"
      "  }},\n  \"entries\": [\n",
      g_capture.config.backend == kBackendVulkan ? "vulkan" : "d3d12",
      g_capture.config.translator_version, g_capture.config.device_features,
      g_capture.config.bindless_resources, g_capture.config.edram_rov,
      g_capture.config.gamma_render_target_as_unorm8, g_capture.config.msaa_2x,
      g_capture.config.draw_resolution_scale_x, g_capture.config.draw_resolution_scale_y);
  for (size_t index = 0; index < entries.size(); ++index) {
    const CaptureEntry& entry = entries[index];
    const char* stage = entry.stage == rex::system::GraphicsShaderStage::kVertex  ? "vertex"
                        : entry.stage == rex::system::GraphicsShaderStage::kPixel ? "pixel"
                                                                                  : "geometry";
    document += fmt::format(
        "    {{\n      \"stage\": \"{}\",\n"
        "      \"guest_hash\": \"{:016X}\",\n"
        "      \"specialization_mask\": \"{:016X}\",\n"
        "      \"bytecode\": \"dxil.blob\",\n"
        "      \"bytecode_offset\": {},\n"
        "      \"bytecode_size\": {},\n"
        "      \"sha256\": \"{}\",\n"
        "      \"texture_bindings\": [",
        stage, entry.guest_hash, entry.specialization_mask, entry.bytecode_offset,
        entry.bytecode_size, DigestHex(entry.digest));
    for (size_t bi = 0; bi < entry.texture_bindings.size(); ++bi) {
      const auto& b = entry.texture_bindings[bi];
      document += fmt::format(
          "{}{{\"bindless_descriptor_index\":{},\"fetch_constant\":{},"
          "\"dimension\":{},\"is_signed\":{}}}",
          bi ? "," : "", b.bindless_descriptor_index, b.fetch_constant, b.dimension, b.is_signed);
    }
    document += "],\n      \"sampler_bindings\": [";
    for (size_t bi = 0; bi < entry.sampler_bindings.size(); ++bi) {
      const auto& b = entry.sampler_bindings[bi];
      document += fmt::format(
          "{}{{\"bindless_descriptor_index\":{},\"fetch_constant\":{},"
          "\"mag_filter\":{},\"min_filter\":{},\"mip_filter\":{},"
          "\"aniso_filter\":{}}}",
          bi ? "," : "", b.bindless_descriptor_index, b.fetch_constant, b.mag_filter, b.min_filter,
          b.mip_filter, b.aniso_filter);
    }
    document += fmt::format("],\n      \"used_texture_mask\": {}\n    }}{}\n",
                            entry.used_texture_mask, index + 1 == entries.size() ? "" : ",");
  }
  document += "  ]\n}\n";
  return WriteFileAtomically(
      g_capture.root / "shader-manifest.json",
      std::as_bytes(std::span<const char>(document.data(), document.size())));
}

void ObserveShaderTranslation(const rex::system::GraphicsShaderTranslationObservation& observation) {
  const auto bytecode = std::as_bytes(std::span(observation.bytecode, observation.bytecode_size));
  const CaptureConfig config{
      observation.translator_version,   observation.backend,
      observation.device_features,      observation.bindless_resources,
      observation.edram_rov,            observation.gamma_render_target_as_unorm8,
      observation.msaa_2x,              observation.draw_resolution_scale_x,
      observation.draw_resolution_scale_y};
  const auto reject = [] {
    std::lock_guard lock(g_capture.mutex);
    ++g_capture.rejected_callbacks;
  };
  const bool geometry = observation.stage == rex::system::GraphicsShaderStage::kGeometry;
  static constexpr uint8_t kSpirvMagic[4] = {0x03, 0x02, 0x23, 0x07};
  const bool magic_valid =
      bytecode.size() >= 4 &&
      (config.backend == kBackendD3D12
           ? std::memcmp(bytecode.data(), "DXBC", 4) == 0
           : config.backend == kBackendVulkan && bytecode.size() % 4 == 0 &&
                 std::memcmp(bytecode.data(), kSpirvMagic, 4) == 0);
  if ((observation.stage != rex::system::GraphicsShaderStage::kVertex &&
       observation.stage != rex::system::GraphicsShaderStage::kPixel && !geometry) ||
      (geometry ? observation.guest_hash != 0 || observation.texture_binding_count ||
                      observation.sampler_binding_count || observation.used_texture_mask
                : observation.guest_hash == 0) ||
      !magic_valid || bytecode.size() > kMaximumBytecodeBytes || !config.translator_version ||
      !config.draw_resolution_scale_x || !config.draw_resolution_scale_y ||
      observation.texture_binding_count > kMaximumBindings ||
      observation.sampler_binding_count > kMaximumBindings ||
      (observation.texture_binding_count && !observation.texture_bindings) ||
      (observation.sampler_binding_count && !observation.sampler_bindings)) {
    reject();
    return;
  }

  CaptureEntry entry;
  entry.stage = observation.stage;
  entry.guest_hash = observation.guest_hash;
  entry.specialization_mask = observation.specialization_mask;
  entry.bytecode_size = bytecode.size();
  if (observation.texture_binding_count) {
    entry.texture_bindings.assign(observation.texture_bindings,
                                  observation.texture_bindings + observation.texture_binding_count);
  }
  if (observation.sampler_binding_count) {
    entry.sampler_bindings.assign(observation.sampler_bindings,
                                  observation.sampler_bindings + observation.sampler_binding_count);
  }
  entry.used_texture_mask = observation.used_texture_mask;
  uint32_t observed_texture_mask = 0;
  for (const auto& binding : entry.texture_bindings) {
    if (binding.fetch_constant >= 32 || binding.dimension > 3 || binding.is_signed > 1) {
      reject();
      return;
    }
    observed_texture_mask |= 1u << binding.fetch_constant;
  }
  if (observed_texture_mask != entry.used_texture_mask) {
    reject();
    return;
  }
  const CaptureIdentity identity{entry.stage, entry.guest_hash, entry.specialization_mask};
  if (!ComputeSha256(bytecode, &entry.digest)) {
    reject();
    return;
  }
  std::lock_guard lock(g_capture.mutex);
  if (!g_capture.active) return;
  if (g_capture.has_config && g_capture.config != config) {
    ++g_capture.rejected_callbacks;
    return;
  }
  if (g_capture.identities.contains(identity)) {
    ++g_capture.duplicate_callbacks;
    return;
  }
  if (g_capture.entries.size() >= kMaximumEntries ||
      bytecode.size() > kMaximumCaptureBytes - g_capture.bytecode_bytes) {
    ++g_capture.rejected_callbacks;
    return;
  }
  entry.bytecode_offset = g_capture.bytecode_bytes;
  if (!g_capture.bytecode_file.write(reinterpret_cast<const char*>(bytecode.data()),
                                     static_cast<std::streamsize>(bytecode.size()))) {
    ++g_capture.rejected_callbacks;
    return;
  }
  g_capture.config = config;
  g_capture.has_config = true;
  g_capture.bytecode_bytes += bytecode.size();
  g_capture.identities.insert(identity);
  g_capture.entries.push_back(std::move(entry));
  const size_t entry_count = g_capture.entries.size();
  if (entry_count >= 256 && (entry_count & (entry_count - 1)) == 0) {
    WriteManifestLocked();
  }
}

}  // namespace

namespace cobalt::native_renderer {

void InstallShaderCapture(rex::system::IGraphicsSystem* graphics_system) {
  const char* raw_dir = std::getenv("COBALT_SHIFT_NATIVE_SHADER_CAPTURE_DIR");
  if (!raw_dir || !*raw_dir) return;
  const std::filesystem::path root(raw_dir);
  if (!graphics_system || !IsCaptureRoot(root)) {
    cobalt::diagnostics::RecordEvent("native_renderer.shader_capture.failure",
                                     {{"reason", "invalid_local_root"}});
    return;
  }
  std::error_code error;
  std::filesystem::create_directories(root, error);
  std::ofstream bytecode_file;
  if (!error) {
    bytecode_file.open(root / "dxil.blob", std::ios::binary | std::ios::trunc);
  }
  if (error || !bytecode_file) {
    cobalt::diagnostics::RecordEvent("native_renderer.shader_capture.failure",
                                     {{"reason", "create_directory_failed"}});
    return;
  }
  {
    std::lock_guard lock(g_capture.mutex);
    g_capture.root = root;
    g_capture.entries.clear();
    g_capture.identities.clear();
    g_capture.bytecode_file = std::move(bytecode_file);
    g_capture.bytecode_bytes = 0;
    g_capture.duplicate_callbacks = 0;
    g_capture.rejected_callbacks = 0;
    g_capture.config = {};
    g_capture.has_config = false;
    g_capture.active = true;
  }
  graphics_system->SetShaderTranslationObserver(&ObserveShaderTranslation);
  cobalt::diagnostics::RecordEvent("native_renderer.shader_capture.installed",
                                   {{"entry_limit", "65535"},
                                    {"byte_limit", "536870912"},
                                    {"output", "local_only"},
                                    {"mode", "pass_through"}});
}

void UninstallShaderCapture(rex::system::IGraphicsSystem* graphics_system) {
  if (graphics_system) {
    graphics_system->SetShaderTranslationObserver(nullptr);
  }
  size_t entries = 0;
  size_t bytes = 0;
  size_t duplicates = 0;
  size_t rejected = 0;
  {
    std::lock_guard lock(g_capture.mutex);
    if (!g_capture.active) return;
    g_capture.active = false;
    if (!g_capture.entries.empty() && !WriteManifestLocked()) {
      ++g_capture.rejected_callbacks;
    }
    g_capture.bytecode_file.close();
    entries = g_capture.entries.size();
    bytes = g_capture.bytecode_bytes;
    duplicates = g_capture.duplicate_callbacks;
    rejected = g_capture.rejected_callbacks;
  }
  cobalt::diagnostics::RecordEvent("native_renderer.shader_capture.summary",
                                   {{"entries", std::to_string(entries)},
                                    {"bytes", std::to_string(bytes)},
                                    {"duplicate_callbacks", std::to_string(duplicates)},
                                    {"rejected_callbacks", std::to_string(rejected)},
                                    {"output", "local_only"},
                                    {"mode", "pass_through"}});
}

}  // namespace cobalt::native_renderer
