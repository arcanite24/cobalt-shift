#include "native_renderer/forzatech_bridge/fm3_car_c4.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace cobalt::native_renderer::forzatech_bridge::fm3_car_c4;

int g_failures = 0;

void Expect(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

void ExpectNear(double a, double b, double eps, const char* msg) {
  if (!std::isfinite(a) || !std::isfinite(b) || std::fabs(a - b) > eps) {
    std::fprintf(stderr, "FAIL: %s (got %.6f, expected %.6f, eps=%.6f)\n", msg, a, b, eps);
    ++g_failures;
  }
}

struct FakeGuestMem {
  std::unordered_map<uint32_t, uint8_t> bytes;
  std::unordered_map<uint32_t, std::vector<uint8_t>> regions;

  void WriteU8(uint32_t addr, uint8_t v) { bytes[addr] = v; }
  void WriteU32Be(uint32_t addr, uint32_t v) {
    bytes[addr + 0u] = uint8_t((v >> 24) & 0xFFu);
    bytes[addr + 1u] = uint8_t((v >> 16) & 0xFFu);
    bytes[addr + 2u] = uint8_t((v >> 8) & 0xFFu);
    bytes[addr + 3u] = uint8_t(v & 0xFFu);
  }
  void WriteF32Be(uint32_t addr, float f) {
    uint32_t u = 0u;
    std::memcpy(&u, &f, 4u);
    WriteU32Be(addr, u);
  }
  void WriteMsvcString28(uint32_t str_addr, const std::string& s, uint32_t heap_addr = 0u) {
    WriteU32Be(str_addr + 0u, 0u);
    if (s.size() < 16u && heap_addr == 0u) {
      for (size_t i = 0; i < s.size(); ++i) WriteU8(str_addr + 4u + uint32_t(i), uint8_t(s[i]));
      WriteU8(str_addr + 4u + uint32_t(s.size()), 0u);
      WriteU32Be(str_addr + 20u, uint32_t(s.size()));
      WriteU32Be(str_addr + 24u, 15u);
    } else {
      WriteU32Be(str_addr + 4u, heap_addr);
      for (size_t i = 0; i < s.size(); ++i) WriteU8(heap_addr + uint32_t(i), uint8_t(s[i]));
      WriteU8(heap_addr + uint32_t(s.size()), 0u);
      WriteU32Be(str_addr + 20u, uint32_t(s.size()));
      WriteU32Be(str_addr + 24u, std::max<uint32_t>(31u, uint32_t(s.size())));
    }
  }

  bool ReadU8(uint32_t addr, uint8_t& out) const {
    auto it = bytes.find(addr);
    if (it == bytes.end()) return false;
    out = it->second;
    return true;
  }
  bool ReadU32(uint32_t addr, uint32_t& out) const {
    uint8_t b0 = 0u, b1 = 0u, b2 = 0u, b3 = 0u;
    if (!ReadU8(addr, b0) || !ReadU8(addr + 1u, b1) || !ReadU8(addr + 2u, b2) ||
        !ReadU8(addr + 3u, b3)) {
      return false;
    }
    out = (uint32_t(b0) << 24) | (uint32_t(b1) << 16) | (uint32_t(b2) << 8) | uint32_t(b3);
    return true;
  }
  bool ReadF32(uint32_t addr, float& out) const {
    uint32_t u = 0u;
    if (!ReadU32(addr, u)) return false;
    std::memcpy(&out, &u, 4u);
    return true;
  }
  const uint8_t* MapRegion(uint32_t addr, uint32_t len) const {
    auto it = regions.find(addr);
    if (it == regions.end() || it->second.size() < len) return nullptr;
    return it->second.data();
  }
};

void WriteTexHandleChain(FakeGuestMem& mem, uint32_t handle_addr, uint32_t tex_res, uint32_t ctex,
                         uint32_t d3dtex, uint32_t state, uint32_t gpu_base, uint32_t fmt,
                         uint32_t w, uint32_t h, uint32_t pitch_px, uint32_t endian, bool tiled) {
  mem.WriteU32Be(handle_addr + kTexHandleResourcePtr, tex_res);
  mem.WriteU32Be(tex_res + kTexResourceState, state);
  mem.WriteU32Be(tex_res + kTexResourceCTexturePtr, ctex);
  mem.WriteU32Be(ctex + kCTextureD3D9TexPtr, d3dtex);
  const uint32_t w0 = (tiled ? (1u << 31) : 0u) | (((pitch_px / 32u) & 0x1FFu) << 22);
  const uint32_t w2 = (gpu_base & ~0xFFFu) | ((endian & 3u) << 6) | (fmt & 0x3Fu);
  const uint32_t w3 = ((w - 1u) & 0x1FFFu) | (((h - 1u) & 0x1FFFu) << 13);
  mem.WriteU32Be(d3dtex + kD3D9TexFetchWord0, w0);
  mem.WriteU32Be(d3dtex + kD3D9TexFetchWord2, w2);
  mem.WriteU32Be(d3dtex + kD3D9TexFetchWord3, w3);
}

void TestCarIdentityStrictAndNegativeControls() {
  FakeGuestMem mem;
  constexpr uint32_t kCar = 0x40000000u;
  constexpr uint32_t kHeapStr = 0x40050000u;

  // Positive 1a: inline 28B MSVC string at CCar + 11892.
  mem.WriteU8(kCar + kCarIsNullCar, 0u);
  mem.WriteU32Be(kCar + kCarId, 423u);
  mem.WriteU32Be(kCar + kCarRaceSlotIndex, 2u);
  mem.WriteMsvcString28(kCar + kCarMediaName, "FOR_Fiesta_09");

  Fm3CarIdentity id{};
  const bool ok1 = ReadFm3CarIdentity(
      kCar, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
      [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); }, id);
  Expect(ok1 && id.valid && id.media_name == "FOR_Fiesta_09" && id.car_id == 423 &&
             id.race_slot == 2,
         "ReadFm3CarIdentity reads inline CCar+11892, car_id+11264, race_slot+11860");

  // Positive 1b: heap-allocated 28B MSVC string (len >= 16).
  mem.WriteMsvcString28(kCar + kCarMediaName, "MIT_EclipseGTS_03", kHeapStr);
  const bool ok2 = ReadFm3CarIdentity(
      kCar, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
      [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); }, id);
  Expect(ok2 && id.valid && id.media_name == "MIT_EclipseGTS_03",
         "ReadFm3CarIdentity reads heap-allocated 28B std::string at CCar+11892");

  // NC-C4-1a: Corrupting CCar+11892 MUST fail even if a decoy valid string sits at +11864!
  mem.WriteMsvcString28(kCar + kCarMediaNameOrig, "AUD_R8_08");
  mem.WriteU32Be(kCar + kCarMediaName + 20u, 999u);  // corrupted len
  Expect(!ReadFm3CarIdentity(
             kCar, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
             [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); }, id),
         "NC-C4-1a: corrupted CCar+11892 fails loudly (retired 11160..12500 scan)");

  // NC-C4-1b: NUL_Car_00 or is_null_car==1 MUST be rejected.
  mem.WriteMsvcString28(kCar + kCarMediaName, "NUL_Car_00");
  Expect(!ReadFm3CarIdentity(
             kCar, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
             [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); }, id),
         "NC-C4-1b: NUL_Car_00 rejected");
  mem.WriteMsvcString28(kCar + kCarMediaName, "FOR_Fiesta_09");
  mem.WriteU8(kCar + kCarIsNullCar, 1u);
  Expect(!ReadFm3CarIdentity(
             kCar, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
             [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); }, id) &&
             id.is_null_car,
         "NC-C4-1c: is_null_car flag rejected");
}

void TestLiveryBlocksAndNegativeControls() {
  FakeGuestMem mem;
  constexpr uint32_t kCarModel = 0x41000000u;
  constexpr uint32_t kTexRes = 0x41100000u;
  constexpr uint32_t kCTex = 0x41110000u;
  constexpr uint32_t kD3DTex = 0x41120000u;
  constexpr uint32_t kGpuBase = 0x50000000u;

  mem.WriteU8(kCarModel + kCarModelHasBodyLivery, 1u);
  // 32x32 tiled BC3 (8x8 blocks -> tiled padded to 32x32 blocks = 1024 * 16 = 16384 B).
  WriteTexHandleChain(mem, kCarModel + kCarModelBodyLiveryHandle0, kTexRes, kCTex, kD3DTex,
                      /*state=*/1u, kGpuBase, kXenosFmtDxt5, 32u, 32u, 32u, /*endian=*/1u,
                      /*tiled=*/true);

  std::vector<uint8_t> gpu_buf(32u * 32u * 16u, 0u);
  // Place a distinct 16-byte BC3 block at tiled coordinate (bx=5, by=3) in 16-bit BE order.
  const uint32_t tiled_idx = XenosTile2D(5u, 3u, 32u, 4u);
  for (uint32_t k = 0u; k < 16u; k += 2u) {
    gpu_buf[size_t(tiled_idx) * 16u + k + 0u] = uint8_t(0xA0u + k + 1u);
    gpu_buf[size_t(tiled_idx) * 16u + k + 1u] = uint8_t(0xA0u + k + 0u);
  }
  mem.regions[kGpuBase] = std::move(gpu_buf);

  Fm3GuestTextureDesc desc{};
  const bool ok_desc = ReadFm3CarLiveryDescriptor(
      kCarModel, 0x1234ull, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
      [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); }, desc);
  Expect(ok_desc && desc.valid && desc.width == 32u && desc.height == 32u &&
             desc.data_format == kXenosFmtDxt5 && desc.tiled,
         "ReadFm3CarLiveryDescriptor decodes FM3 CCarModel+1044 -> +184 -> +4 fetch words");

  std::vector<uint8_t> out_blocks;
  uint32_t out_fmt = 0u;
  const bool ok_ext = ExtractFm3XenosTextureBlocks(
      desc, [&](uint32_t a, uint32_t len) { return mem.MapRegion(a, len); }, out_blocks, out_fmt);
  Expect(ok_ext && out_fmt == SHIFT_LIVERY_FMT_BC3 && out_blocks.size() == 8u * 8u * 16u,
         "ExtractFm3XenosTextureBlocks untiles BC3 payload");
  if (ok_ext) {
    const size_t linear_ofs = (size_t(3u) * 8u + 5u) * 16u;
    bool bytes_match = true;
    for (uint32_t k = 0u; k < 16u; ++k) {
      if (out_blocks[linear_ofs + k] != uint8_t(0xA0u + k)) bytes_match = false;
    }
    Expect(bytes_match, "Tiled BC3 block (5,3) untiled and 16-bit endian-swapped bit-accurately");
  }

  // Also test 2048x2048 BC1 descriptor parsing.
  WriteTexHandleChain(mem, kCarModel + kCarModelBodyLiveryHandle0, kTexRes, kCTex, kD3DTex, 1u,
                      kGpuBase, kXenosFmtDxt1, 2048u, 2048u, 2048u, 1u, true);
  Expect(ReadFm3CarLiveryDescriptor(
             kCarModel, 0x1234ull, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
             [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); }, desc) &&
             desc.width == 2048u && desc.height == 2048u && desc.data_format == kXenosFmtDxt1,
         "2048x2048 BC1 livery descriptor decoded cleanly");

  // NC-C4-2: state==6 (unloaded) or has_body_livery==0 MUST fail loudly.
  WriteTexHandleChain(mem, kCarModel + kCarModelBodyLiveryHandle0, kTexRes, kCTex, kD3DTex,
                      kTexResourceInvalidState, kGpuBase, kXenosFmtDxt1, 1024u, 1024u, 1024u, 1u,
                      true);
  Expect(!ReadFm3CarLiveryDescriptor(
             kCarModel, 0x1234ull, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
             [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); }, desc),
         "NC-C4-2a: unloaded CTextureResource (state==6) rejected");
  WriteTexHandleChain(mem, kCarModel + kCarModelBodyLiveryHandle0, kTexRes, kCTex, kD3DTex, 1u,
                      kGpuBase, kXenosFmtDxt1, 1024u, 1024u, 1024u, 1u, true);
  mem.WriteU8(kCarModel + kCarModelHasBodyLivery, 0u);
  Expect(!ReadFm3CarLiveryDescriptor(
             kCarModel, 0x1234ull, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
             [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); }, desc),
         "NC-C4-2b: has_body_livery==0 rejected");
}

void TestDigitalGaugeStrict512x288AndNegativeControls() {
  FakeGuestMem mem;
  constexpr uint32_t kCar = 0x42000000u;
  constexpr uint32_t kTexRes = 0x42100000u;
  constexpr uint32_t kCTex = 0x42110000u;
  constexpr uint32_t kD3DTex = 0x42120000u;
  constexpr uint32_t kGpuBase = 0x52000000u;

  WriteTexHandleChain(mem, kCar + kCarDigitalGaugeHandle, kTexRes, kCTex, kD3DTex, 1u, kGpuBase,
                      kXenosFmtA8R8G8B8, 512u, 288u, 512u, 0u, false);

  std::vector<uint8_t> gpu_argb(512u * 288u * 4u, 0u);
  // Pixel (10, 20) in Xbox 360 BE A8R8G8B8: A=0xFF, R=0x12, G=0x34, B=0x56.
  const size_t pofs = (20u * 512u + 10u) * 4u;
  gpu_argb[pofs + 0u] = 0xFFu;
  gpu_argb[pofs + 1u] = 0x12u;
  gpu_argb[pofs + 2u] = 0x34u;
  gpu_argb[pofs + 3u] = 0x56u;
  mem.regions[kGpuBase] = gpu_argb;

  Fm3GuestTextureDesc dg{};
  const bool ok = ReadFm3DigitalGaugeDescriptor(
      kCar, 0u, 0u, 0xCAFEull, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); }, dg);
  Expect(ok && dg.valid && dg.width == 512u && dg.height == 288u &&
             dg.data_format == kXenosFmtA8R8G8B8,
         "ReadFm3DigitalGaugeDescriptor accepts exact retail 512x288 A8R8G8B8 DigitalGaugeTexture");

  std::vector<uint8_t> rgba;
  uint32_t fmt = 0u;
  const bool ext_ok = ExtractFm3XenosTextureBlocks(
      dg, [&](uint32_t a, uint32_t len) { return mem.MapRegion(a, len); }, rgba, fmt);
  Expect(ext_ok && fmt == SHIFT_LIVERY_FMT_RGBA8 && rgba.size() == 512u * 288u * 4u,
         "512x288 DigitalGaugeTexture extracts cleanly to RGBA8");
  if (ext_ok) {
    Expect(rgba[pofs + 0u] == 0x12u && rgba[pofs + 1u] == 0x34u && rgba[pofs + 2u] == 0x56u &&
               rgba[pofs + 3u] == 0xFFu,
           "BE A8R8G8B8 pixel (10,20) decoded to RGBA8 (R=12, G=34, B=56, A=FF)");
    const uint64_t h1 = HashTextureSample64(rgba);
    rgba[0] ^= 0xFFu;
    const uint64_t h2 = HashTextureSample64(rgba);
    Expect(h1 != h2, "DigitalGaugeTexture hash detects live frame updates");
  }

  // NC-C4-3a: Wrong dimensions (512x256 instead of 512x288) MUST be rejected loudly!
  WriteTexHandleChain(mem, kCar + kCarDigitalGaugeHandle, kTexRes, kCTex, kD3DTex, 1u, kGpuBase,
                      kXenosFmtA8R8G8B8, 512u, 256u, 512u, 0u, false);
  Expect(!ReadFm3DigitalGaugeDescriptor(
             kCar, 0u, 0u, 0xCAFEull, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
             dg),
         "NC-C4-3a: stale/mismatched DigitalGaugeTexture dimensions (512x256 != 512x288) rejected");

  // NC-C4-3b: Wrong format (DXT1 instead of A8R8G8B8) MUST be rejected loudly!
  WriteTexHandleChain(mem, kCar + kCarDigitalGaugeHandle, kTexRes, kCTex, kD3DTex, 1u, kGpuBase,
                      kXenosFmtDxt1, 512u, 288u, 512u, 1u, true);
  Expect(!ReadFm3DigitalGaugeDescriptor(
             kCar, 0u, 0u, 0xCAFEull, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
             dg),
         "NC-C4-3b: non-A8R8G8B8 DigitalGaugeTexture rejected");
}

void TestCarDamageExAndNegativeControls() {
  FakeGuestMem mem;
  constexpr uint32_t kCar = 0x43000000u;
  constexpr uint32_t kCarModel = 0x43100000u;
  constexpr uint32_t kVec = 0x43200000u;
  constexpr uint32_t kPart0 = 0x43300000u;
  constexpr uint32_t kPart1 = 0x43301000u;
  constexpr uint32_t kPart2 = 0x43302000u;
  constexpr uint32_t kPart3 = 0x43303000u;

  mem.WriteF32Be(kCarModel + kCarModelDirt, 0.45f);
  mem.WriteU32Be(kCarModel + kCarModelSubmodelsBegin, kVec);
  mem.WriteU32Be(kCarModel + kCarModelSubmodelsEnd, kVec + 4u * 8u);
  mem.WriteU32Be(kVec + 0u, kPart0);
  mem.WriteU32Be(kVec + 8u, kPart1);
  mem.WriteU32Be(kVec + 16u, kPart2);
  mem.WriteU32Be(kVec + 24u, kPart3);

  // Part 0: bumperF detached.
  mem.WriteMsvcString28(kPart0 + kCarSubModelName, "bumperF");
  mem.WriteU8(kPart0 + kCarSubModelIsDetached, 1u);
  mem.WriteF32Be(kPart0 + kCarSubModelDamage, 0.7f);

  // Part 1: wing detached.
  mem.WriteMsvcString28(kPart1 + kCarSubModelName, "wing");
  mem.WriteU8(kPart1 + kCarSubModelIsDetached, 1u);
  mem.WriteF32Be(kPart1 + kCarSubModelDamage, 0.5f);

  // Part 2: glassF (windshield) damaged 0.8 (pane 0 never sets glass_broken_mask bit 0).
  mem.WriteMsvcString28(kPart2 + kCarSubModelName, "glassF");
  mem.WriteU8(kPart2 + kCarSubModelIsDetached, 0u);
  mem.WriteU8(kPart2 + kCarSubModelIsGlassBroken, 1u);
  mem.WriteF32Be(kPart2 + kCarSubModelDamage, 0.8f);

  // Part 3: glassR damaged 1.5 and shattered (pane 1 sets bit 1).
  mem.WriteMsvcString28(kPart3 + kCarSubModelName, "glassR");
  mem.WriteU8(kPart3 + kCarSubModelIsDetached, 0u);
  mem.WriteU8(kPart3 + kCarSubModelIsGlassBroken, 1u);
  mem.WriteF32Be(kPart3 + kCarSubModelDamage, 1.5f);

  Fm3CarDamageSnapshot dmg{};
  const bool ok = ReadFm3CarDamageState(
      kCar, kCarModel, 0x5678ull, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
      [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); },
      [&](uint32_t a, float& v) { return mem.ReadF32(a, v); }, dmg);
  Expect(ok && dmg.valid && dmg.submodel_count == 4u, "ReadFm3CarDamageState reads 4 submodels");
  ExpectNear(dmg.body_dirt, 0.45, 1e-5, "body_dirt == 0.45");
  ExpectNear(dmg.overall_damage, 1.0, 1e-5, "overall_damage clamped to 1.0");
  Expect(dmg.detached_mask == ((1u << 0) | (1u << 4)), "detached_mask == bumperF | wing");
  Expect(dmg.glass_broken_mask == (1u << 1), "glass_broken_mask == glassR only (pane 0 stays intact)");
  ExpectNear(dmg.glass_damage[0], 1.0 - std::exp(-0.8), 1e-4, "glass_damage[0] == 1-exp(-0.8)");
  ExpectNear(dmg.glass_damage[1], 1.0 - std::exp(-1.5), 1e-4, "glass_damage[1] == 1-exp(-1.5)");

  // NC-C4-4: Clearing bumperF detached byte MUST change detached_mask and fail parity check!
  mem.WriteU8(kPart0 + kCarSubModelIsDetached, 0u);
  Fm3CarDamageSnapshot dmg_nc{};
  ReadFm3CarDamageState(
      kCar, kCarModel, 0x5678ull, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
      [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); },
      [&](uint32_t a, float& v) { return mem.ReadF32(a, v); }, dmg_nc);
  Expect(dmg_nc.detached_mask != dmg.detached_mask && (dmg_nc.detached_mask & 1u) == 0u,
         "NC-C4-4: clearing bumperF detached bit changes detached_mask cleanly");
}

void TestRearviewMirrorFrustumAndNegativeControls() {
  const double car_pos[3] = {10.0, 2.0, -50.0};
  const float rx[3] = {1.0f, 0.0f, 0.0f};
  const float ry[3] = {0.0f, 1.0f, 0.0f};
  const float rz[3] = {0.0f, 0.0f, 1.0f};
  float eye[3]{};
  float vp[16]{};

  const bool ok = ComputeFm3RearviewMirrorCamera(car_pos, rx, ry, rz, eye, vp);
  Expect(ok, "ComputeFm3RearviewMirrorCamera succeeds");
  // Exact FM3 eye = pos + (0, +1.0, 0) - 0.75 * fwd = (10.0, 3.0, -50.75).
  ExpectNear(eye[0], 10.0, 1e-5, "mirror eye.x");
  ExpectNear(eye[1], 3.0, 1e-5, "mirror eye.y == pos.y + 1.0");
  ExpectNear(eye[2], -50.75, 1e-5, "mirror eye.z == pos.z - 0.75*fwd.z");

  // Exact FM3 projection constants: fovY=15 deg, aspect=4.5, NO horizontal flip (vp[0] > 0).
  const double expected_fy = 1.0 / std::tan(15.0 * 3.14159265358979323846 / 360.0);
  const double expected_fx = expected_fy / 4.5;
  ExpectNear(vp[0], expected_fx, 1e-4, "mirror vp[0] == +f_x (fovY=15 deg, aspect=4.5, no flip)");
  ExpectNear(vp[5], -expected_fy, 1e-4, "mirror vp[5] == -f_y (fovY=15 deg)");

  // Project near plane point behind car: P = eye + 0.2 * (-fwd) -> reversed-Z ndc_z == 1.0.
  auto project_z = [&](double dist_behind) -> double {
    const double px = eye[0];
    const double py = eye[1];
    const double pz = eye[2] - dist_behind;
    const double cz = vp[2] * px + vp[6] * py + vp[10] * pz + vp[14];
    const double cw = vp[3] * px + vp[7] * py + vp[11] * pz + vp[15];
    return cz / cw;
  };
  ExpectNear(project_z(0.2), 1.0, 1e-4, "mirror reversed-Z near=0.2 maps to ndc_z=1.0");
  ExpectNear(project_z(5000.0), 0.0, 1e-4, "mirror reversed-Z far=5000.0 maps to ndc_z=0.0");

  // NC-C4-5: Verify old guessed aspect=3.5 / fovY=0.60 rad / flipped projection fail strict check!
  const double bad_fy = 1.0 / std::tan(0.30);
  const double bad_fx = bad_fy / 3.5;
  Expect(std::fabs(vp[0] - bad_fx) > 0.5 && std::fabs(-vp[5] - bad_fy) > 2.0,
         "NC-C4-5a: old guessed aspect=3.5 / fovY=0.60 rad rejected");
  Expect(vp[0] > 0.0f, "NC-C4-5b: horizontal flip (vp[0] < 0) rejected");
}

}  // namespace

int main() {
  TestCarIdentityStrictAndNegativeControls();
  TestLiveryBlocksAndNegativeControls();
  TestDigitalGaugeStrict512x288AndNegativeControls();
  TestCarDamageExAndNegativeControls();
  TestRearviewMirrorFrustumAndNegativeControls();
  if (g_failures > 0) {
    std::fprintf(stderr, "fm3_car_c4_tests: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("fm3_car_c4_tests: PASS (all positive + NC-C4-1..5 negative controls)\n");
  return 0;
}
