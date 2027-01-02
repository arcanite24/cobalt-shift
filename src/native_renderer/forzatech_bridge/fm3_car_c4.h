#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <shift/forzatech_render_api.h>

namespace cobalt::native_renderer::forzatech_bridge {

// Verified FM3 Ultimate Collection (v0.0.0.8, 4D53084D) vehicle identity,
// BC1/BC3 livery, damage_ex, rearview mirror, and 512x288 DigitalGaugeTexture
// layout constants. Every address and offset was traced directly in
// .local/generated/default/cobalt_shift_recomp.*.cpp.
namespace fm3_car_c4 {

// CCar (vtbl 0x82006A70):
inline constexpr uint32_t kCarDynamicsPtr = 11152u;        // 0x2B90 ICarDynamics*
inline constexpr uint32_t kCarPresentationPtr = 11156u;    // 0x2B94 ICarPresentation*
inline constexpr uint32_t kCarId = 11264u;                 // 0x2C00 i32 Data_Car.Id
inline constexpr uint32_t kCarIsPlayerFocus = 11856u;      // 0x2E50 u8
inline constexpr uint32_t kCarRaceSlotIndex = 11860u;      // 0x2E54 i32 (0..7)
inline constexpr uint32_t kCarMediaNameOrig = 11864u;      // 0x2E58 28B MSVC std::string
inline constexpr uint32_t kCarMediaName = 11892u;          // 0x2E74 28B MSVC std::string (sub_82237E00)
inline constexpr uint32_t kCarIsNullCar = 12004u;          // u8 ("NUL_Car_00")
inline constexpr uint32_t kCarDigitalGaugeHandle = 13964u; // 0x368C 32B CTextureHandle (512x288 A8R8G8B8)
inline constexpr uint32_t kCarBodyDirt = 14336u;           // 0x3800 f32
inline constexpr uint32_t kCarSteerWheelRad = 14496u;      // 0x38A0 f32 damped wheel angle (sub_822091F8 -> sub_821F93D8 -> vt[29])

// CCarPresentation@Presentation_Unified (vtbl 0x82074B44):
inline constexpr uint32_t kCarPresVtable = 0x82074B44u;
inline constexpr uint32_t kCarPresDeferredVtableA = 0x82100D9Cu;
inline constexpr uint32_t kCarPresDeferredVtableB = 0x82100C84u;
inline constexpr uint32_t kCarPresChassisXformRaw = 80u;       // 0x50 float4x4 row-major M_chassis
inline constexpr uint32_t kCarPresWheelXformBase = 144u;       // 0x90 4 x float4x4 (M_4368 * M_wheel, vt[25] 0x821FC6C0)
inline constexpr uint32_t kCarPresWheelXformStride = 64u;      // sizeof(float4x4) per wheel (FL,FR,RL,RR)
inline constexpr uint32_t kCarPresChassisXformFlipped = 912u;  // 0x390 float4x4 (M_4368 * M_chassis, sub_821E0988)
inline constexpr uint32_t kCarPresDigitalGaugeHandle = 4564u;  // 0x11D4 32B CTextureHandle
inline constexpr uint32_t kCarPresSteerWheelRad = 4640u;       // 0x1220 f32 (vt[29] 0x825910E8 -> sub_8258F250)
inline constexpr uint32_t kCarPresCarModelPtr = 4872u;         // CCarModel*
inline constexpr float kMaxShowroomSteerRad = 1.2f;            // matches race wa+44 validity bound
inline constexpr float kMaxShowroomSteerWheelRad = 16.0f;      // generous bound for lock-to-lock wheel rad

// CCarModel (vtbl 0x82001E1C, at pres + 4872):
inline constexpr uint32_t kCarModelHasBodyLivery = 1040u;     // u8
inline constexpr uint32_t kCarModelHasAltLivery = 1041u;      // u8
inline constexpr uint32_t kCarModelBodyLiveryHandle0 = 1044u; // 32B TResourceHandle<CTextureResource>
inline constexpr uint32_t kCarModelHasAlphaLivery = 1176u;    // u8
inline constexpr uint32_t kCarModelDirt = 1204u;              // 0x4B4 f32
inline constexpr uint32_t kCarModelDigitalGaugeHandle = 15460u; // 0x3C64 32B CTextureHandle
inline constexpr uint32_t kCarModelSubmodelsBegin = 33680u;   // 33668 + 12 (8B stride {CCarSubModel*, ...})
inline constexpr uint32_t kCarModelSubmodelsEnd = 33684u;     // 33668 + 16
inline constexpr uint32_t kCarModelMaxSubmodels = 256u;

// CCarSubModel:
inline constexpr uint32_t kCarSubModelName = 0u;              // 28B MSVC std::string
inline constexpr uint32_t kCarSubModelIsDetached = 28u;       // u8 (sub_8280BAF0)
inline constexpr uint32_t kCarSubModelIsBroken = 29u;         // u8
inline constexpr uint32_t kCarSubModelIsGlassBroken = 30u;    // u8
inline constexpr uint32_t kCarSubModelDamage = 256u;          // f32 raw damage

// TResourceHandle<CTextureResource> -> CTextureResource -> CTexture -> D3D9Tex
// Verified in sub_827854B8 -> sub_82249918 -> sub_82249590:
inline constexpr uint32_t kTexHandleResourcePtr = 28u;        // CTextureResource*
inline constexpr uint32_t kTexResourceState = 36u;            // u32 (6 == unloaded/invalid)
inline constexpr uint32_t kTexResourceInvalidState = 6u;
inline constexpr uint32_t kTexResourceCTexturePtr = 184u;     // CTexture* (FM3=+184 vs FH1=+168)
inline constexpr uint32_t kCTextureD3D9TexPtr = 4u;           // IDirect3DTexture9*
inline constexpr uint32_t kD3D9TexFetchWord0 = 28u;           // tiled(31), pitch_px((22..30)*32)
inline constexpr uint32_t kD3D9TexFetchWord2 = 36u;           // base(&~0xFFF), endian(6..7), fmt(0..5)
inline constexpr uint32_t kD3D9TexFetchWord3 = 40u;           // w-1(0..12), h-1(13..25)

// Xenos GPU texture formats (GPUTEXTUREFORMAT):
inline constexpr uint32_t kXenosFmtA8R8G8B8 = 0x06u;
inline constexpr uint32_t kXenosFmtDxt1 = 0x12u;
inline constexpr uint32_t kXenosFmtDxt5 = 0x14u;

// Strict retail FM3 Dash_*.zip DigitalGaugeTexture dimensions (sub_82238D90 -> sub_827862E8):
inline constexpr uint32_t kDigitalGaugeWidth = 512u;
inline constexpr uint32_t kDigitalGaugeHeight = 288u;

// Verified FM3 Rearview Mirror projection & view constants (sub_827FC5E0, sub_827FC7B8,
// sub_827FBD50, sub_821E3C50): 384x128 RT, fovY=15 deg, aspect=4.5, near=0.2, far=5000.
inline constexpr uint32_t kMirrorRtWidth = 384u;
inline constexpr uint32_t kMirrorRtHeight = 128u;
inline constexpr float kMirrorFovYDeg = 15.0f;
inline constexpr float kMirrorFovYRad = 15.0f * 3.14159265358979323846f / 180.0f;
inline constexpr float kMirrorAspect = 4.5f;
inline constexpr float kMirrorNear = 0.2f;
inline constexpr float kMirrorFar = 5000.0f;
inline constexpr float kMirrorEyeUpOffset = 1.0f;
inline constexpr float kMirrorEyeBackOffset = 0.75f;

// Reads a 28-byte Xbox 360 MSVC std::string:
//   +0..+3   allocator/proxy
//   +4..+19  inline char[16] (if cap < 16) OR big-endian heap ptr (if cap >= 16)
//   +20..+23 u32 len
//   +24..+27 u32 cap
template <typename ReadU32Fn, typename ReadU8Fn>
inline bool ReadFm3MsvcString28(uint32_t str_addr, ReadU32Fn&& read_u32, ReadU8Fn&& read_u8,
                                std::string& out, uint32_t max_len = 64u) {
  out.clear();
  if (!str_addr) return false;
  uint32_t slen = 0u, scap = 0u;
  if (!read_u32(str_addr + 20u, slen) || !read_u32(str_addr + 24u, scap)) {
    return false;
  }
  if (slen == 0u || slen > max_len || scap < 15u || scap > 512u || slen > scap) {
    return false;
  }
  uint32_t data_addr = str_addr + 4u;
  if (scap >= 16u) {
    uint32_t heap_ptr = 0u;
    if (!read_u32(str_addr + 4u, heap_ptr) || heap_ptr < 0x00010000u || heap_ptr >= 0xE0000000u) {
      return false;
    }
    data_addr = heap_ptr;
  }
  out.resize(slen);
  for (uint32_t i = 0u; i < slen; ++i) {
    uint8_t ch = 0u;
    if (!read_u8(data_addr + i, ch) || ch == 0u) {
      out.clear();
      return false;
    }
    out[i] = static_cast<char>(ch);
  }
  uint8_t nul = 1u;
  if (!read_u8(data_addr + slen, nul) || nul != 0u) {
    out.clear();
    return false;
  }
  return true;
}

inline bool IsValidFm3CarMediaName(const std::string& name) {
  if (name.size() < 5u || name.size() > 36u) return false;
  if (name == "NUL_Car_00" || name == "nul_car_00") return false;
  if (!std::isalpha(static_cast<unsigned char>(name[0])) ||
      !std::isalpha(static_cast<unsigned char>(name[1]))) {
    return false;
  }
  bool has_underscore = false;
  for (unsigned char ch : name) {
    if (ch == '_') {
      has_underscore = true;
    } else if (!std::isalnum(ch)) {
      return false;
    }
  }
  return has_underscore;
}

struct Fm3CarIdentity {
  bool valid = false;
  int32_t car_id = 0;
  int32_t race_slot = -1;
  bool is_null_car = false;
  std::string media_name;
};

// Strictly reads FM3 CCar identity from verified offsets (+11892 media_name,
// +11264 car_id, +11860 race_slot_index, +12004 is_null_car). Retires the
// old 11160..12500 heuristic scan completely.
template <typename ReadU32Fn, typename ReadU8Fn>
inline bool ReadFm3CarIdentity(uint32_t car_addr, ReadU32Fn&& read_u32, ReadU8Fn&& read_u8,
                               Fm3CarIdentity& out) {
  out = {};
  if (!car_addr) return false;
  uint8_t null_flag = 0u;
  if (read_u8(car_addr + kCarIsNullCar, null_flag) && null_flag != 0u) {
    out.is_null_car = true;
    return false;
  }
  uint32_t raw_id = 0u;
  if (read_u32(car_addr + kCarId, raw_id)) {
    out.car_id = static_cast<int32_t>(raw_id);
  }
  uint32_t raw_slot = 0xFFFFFFFFu;
  if (read_u32(car_addr + kCarRaceSlotIndex, raw_slot)) {
    const int32_t slot = static_cast<int32_t>(raw_slot);
    if (slot >= 0 && slot < 16) out.race_slot = slot;
  }
  std::string name;
  if (!ReadFm3MsvcString28(car_addr + kCarMediaName, read_u32, read_u8, name, 36u)) {
    return false;
  }
  if (!IsValidFm3CarMediaName(name)) {
    return false;
  }
  out.media_name = std::move(name);
  out.valid = true;
  return true;
}

struct Fm3GuestTextureDesc {
  bool valid = false;
  uint64_t stable_id = 0u;
  uint32_t base_addr = 0u;
  uint32_t data_format = 0u;
  uint32_t width = 0u;
  uint32_t height = 0u;
  uint32_t pitch_px = 0u;
  uint32_t endian = 0u;
  bool tiled = false;
};

// Reads an FM3 32-byte TResourceHandle<CTextureResource> into its Xenos GPU
// texture fetch descriptor (base_addr, data_format, width, height, pitch_px,
// endian, tiled).
template <typename ReadU32Fn>
inline bool ReadFm3TextureHandleD3D(uint32_t handle_addr, uint64_t stable_id, ReadU32Fn&& read_u32,
                                    Fm3GuestTextureDesc& out) {
  out = {};
  out.stable_id = stable_id;
  if (!handle_addr) return false;
  uint32_t tex_res = 0u;
  if (!read_u32(handle_addr + kTexHandleResourcePtr, tex_res) || !tex_res) return false;
  uint32_t state = 0u;
  if (!read_u32(tex_res + kTexResourceState, state) || state == kTexResourceInvalidState) {
    return false;
  }
  uint32_t ctex = 0u;
  if (!read_u32(tex_res + kTexResourceCTexturePtr, ctex) || !ctex) return false;
  uint32_t d3dtex = 0u;
  if (!read_u32(ctex + kCTextureD3D9TexPtr, d3dtex) || !d3dtex) return false;

  uint32_t w0 = 0u, w2 = 0u, w3 = 0u;
  if (!read_u32(d3dtex + kD3D9TexFetchWord0, w0) ||
      !read_u32(d3dtex + kD3D9TexFetchWord2, w2) ||
      !read_u32(d3dtex + kD3D9TexFetchWord3, w3)) {
    return false;
  }
  const uint32_t base_addr = w2 & ~0xFFFu;
  const uint32_t fmt = w2 & 0x3Fu;
  const uint32_t w = (w3 & 0x1FFFu) + 1u;
  const uint32_t h = ((w3 >> 13) & 0x1FFFu) + 1u;
  if (!base_addr || w < 32u || h < 32u || w > 2048u || h > 2048u) return false;

  out.valid = true;
  out.base_addr = base_addr;
  out.data_format = fmt;
  out.width = w;
  out.height = h;
  out.pitch_px = ((w0 >> 22) & 0x1FFu) * 32u;
  out.endian = (w2 >> 6) & 3u;
  out.tiled = (w0 >> 31) != 0u;
  return true;
}

// Reads FM3 CCarModel baked body livery descriptor (2048^2 / 1024^2 BC1/BC3/RGBA8).
template <typename ReadU32Fn, typename ReadU8Fn>
inline bool ReadFm3CarLiveryDescriptor(uint32_t car_model_addr, uint64_t stable_id,
                                       ReadU32Fn&& read_u32, ReadU8Fn&& read_u8,
                                       Fm3GuestTextureDesc& out) {
  out = {};
  out.stable_id = stable_id;
  if (!car_model_addr) return false;
  uint8_t has_liv = 0u;
  if (!read_u8(car_model_addr + kCarModelHasBodyLivery, has_liv) || has_liv == 0u) {
    return false;
  }
  if (!ReadFm3TextureHandleD3D(car_model_addr + kCarModelBodyLiveryHandle0, stable_id, read_u32,
                               out)) {
    return false;
  }
  if (out.data_format != kXenosFmtDxt1 && out.data_format != kXenosFmtDxt5 &&
      out.data_format != kXenosFmtA8R8G8B8) {
    out = {};
    out.stable_id = stable_id;
    return false;
  }
  return true;
}

// Reads FM3 retail Dash_*.zip DigitalGaugeTexture descriptor (CCar+13964,
// mirrored at pres+4564 / carModel+15460) and enforces STRICT 512x288 A8R8G8B8!
template <typename ReadU32Fn>
inline bool ReadFm3DigitalGaugeDescriptor(uint32_t car_addr, uint32_t pres_addr,
                                          uint32_t car_model_addr, uint64_t stable_id,
                                          ReadU32Fn&& read_u32, Fm3GuestTextureDesc& out) {
  out = {};
  out.stable_id = stable_id;
  const uint32_t candidates[3] = {
      car_addr ? (car_addr + kCarDigitalGaugeHandle) : 0u,
      pres_addr ? (pres_addr + kCarPresDigitalGaugeHandle) : 0u,
      car_model_addr ? (car_model_addr + kCarModelDigitalGaugeHandle) : 0u,
  };
  for (uint32_t h_addr : candidates) {
    if (!h_addr) continue;
    Fm3GuestTextureDesc cand{};
    if (!ReadFm3TextureHandleD3D(h_addr, stable_id, read_u32, cand)) continue;
    // Strict retail Dash_*.zip DigitalGaugeTexture contract (sub_82238D90):
    // MUST be exact 512x288 D3DFMT_A8R8G8B8 (never accept mismatched/stale textures!).
    if (cand.width == kDigitalGaugeWidth && cand.height == kDigitalGaugeHeight &&
        cand.data_format == kXenosFmtA8R8G8B8) {
      out = cand;
      return true;
    }
  }
  return false;
}

// Xbox 360 Xenos 2D macro-tile (32x32) + micro-tile (8x8) block address.
inline uint32_t XenosTile2D(uint32_t x, uint32_t y, uint32_t pitch_blocks, uint32_t log2_bpb) {
  const uint32_t macro = ((x >> 5) + (y >> 5) * ((pitch_blocks + 31u) >> 5)) << (log2_bpb + 7u);
  const uint32_t micro = (((x & 7u) + ((y & 6u) << 2)) << log2_bpb);
  const uint32_t offset =
      macro + ((micro & ~15u) << 1) + (micro & 15u) + ((y & 8u) << (3u + log2_bpb));
  return (((offset & ~511u) << 3) + ((offset & 448u) << 2) + (offset & 63u) +
          ((y & 16u) << 7) + (((((y & 8u) >> 2) + (x >> 3)) & 3u) << 6) + ((y & 1u) << 4u)) >>
         log2_bpb;
}

// Zero-decode Xenos untile + endian swap directly into Vulkan BC1/BC3/RGBA8 payload.
// map_range(addr, byte_size) -> const uint8_t* (or nullptr if unreadable).
template <typename MapRangeFn>
inline bool ExtractFm3XenosTextureBlocks(const Fm3GuestTextureDesc& desc, MapRangeFn&& map_range,
                                         std::vector<uint8_t>& out, uint32_t& out_format) {
  if (!desc.valid || desc.width == 0u || desc.height == 0u) return false;
  if (desc.data_format == kXenosFmtDxt1 || desc.data_format == kXenosFmtDxt5) {
    const bool is_dxt5 = (desc.data_format == kXenosFmtDxt5);
    const uint32_t bw = (desc.width + 3u) / 4u;
    const uint32_t bh = (desc.height + 3u) / 4u;
    const uint32_t pitch_hint_b =
        (desc.pitch_px >= desc.width) ? ((desc.pitch_px + 3u) / 4u) : bw;
    const uint32_t pitch_b = desc.tiled ? ((pitch_hint_b + 31u) & ~31u) : pitch_hint_b;
    const uint32_t h_b = desc.tiled ? ((bh + 31u) & ~31u) : bh;
    const uint32_t bpb = is_dxt5 ? 16u : 8u;
    const uint32_t log2_bpb = is_dxt5 ? 4u : 3u;
    const uint32_t total_bytes = pitch_b * h_b * bpb;
    const uint8_t* src = map_range(desc.base_addr, total_bytes);
    if (!src) return false;
    out.resize(size_t(bw) * size_t(bh) * bpb);
    const bool swap16 = (desc.endian == 1u || desc.endian == 0u);  // Xenos DXT stores 8-in-16 BE
    const bool swap32 = (desc.endian == 2u);
    for (uint32_t by = 0u; by < bh; ++by) {
      for (uint32_t bx = 0u; bx < bw; ++bx) {
        const uint32_t bi =
            desc.tiled ? XenosTile2D(bx, by, pitch_b, log2_bpb) : (by * pitch_b + bx);
        const uint8_t* s = src + size_t(bi) * bpb;
        uint8_t* d = out.data() + (size_t(by) * bw + bx) * bpb;
        if (swap32) {
          for (uint32_t k = 0u; k < bpb; k += 4u) {
            d[k + 0] = s[k + 3];
            d[k + 1] = s[k + 2];
            d[k + 2] = s[k + 1];
            d[k + 3] = s[k + 0];
          }
        } else if (swap16) {
          for (uint32_t k = 0u; k < bpb; k += 2u) {
            d[k + 0] = s[k + 1];
            d[k + 1] = s[k + 0];
          }
        } else {
          std::memcpy(d, s, bpb);
        }
      }
    }
    out_format = is_dxt5 ? SHIFT_LIVERY_FMT_BC3 : SHIFT_LIVERY_FMT_BC1;
    return true;
  }
  if (desc.data_format == kXenosFmtA8R8G8B8) {
    const uint32_t pitch_hint = (desc.pitch_px >= desc.width) ? desc.pitch_px : desc.width;
    const uint32_t pitch = desc.tiled ? ((pitch_hint + 31u) & ~31u) : pitch_hint;
    const uint32_t h_al = desc.tiled ? ((desc.height + 31u) & ~31u) : desc.height;
    const uint32_t total_bytes = pitch * h_al * 4u;
    const uint8_t* raw = map_range(desc.base_addr, total_bytes);
    if (!raw) return false;
    out.resize(size_t(desc.width) * size_t(desc.height) * 4u);
    for (uint32_t y = 0u; y < desc.height; ++y) {
      for (uint32_t x = 0u; x < desc.width; ++x) {
        const uint32_t idx = desc.tiled ? XenosTile2D(x, y, pitch, 2u) : (y * pitch + x);
        const uint8_t* sp = raw + size_t(idx) * 4u;
        // Xbox 360 D3DFMT_A8R8G8B8 big-endian bytes in memory: [A, R, G, B].
        const uint32_t px = (uint32_t(sp[0]) << 24) | (uint32_t(sp[1]) << 16) |
                            (uint32_t(sp[2]) << 8) | uint32_t(sp[3]);
        uint8_t* d = &out[(size_t(y) * desc.width + x) * 4u];
        d[0] = uint8_t((px >> 16) & 0xFFu);  // R
        d[1] = uint8_t((px >> 8) & 0xFFu);   // G
        d[2] = uint8_t(px & 0xFFu);          // B
        d[3] = uint8_t((px >> 24) & 0xFFu);  // A
      }
    }
    out_format = SHIFT_LIVERY_FMT_RGBA8;
    return true;
  }
  return false;
}

inline uint64_t HashTextureSample64(const std::vector<uint8_t>& buf) {
  uint64_t h = 14695981039346656037ull;
  if (buf.empty()) return 0u;
  const size_t step = std::max<size_t>(1u, buf.size() / 4096u);
  for (size_t i = 0; i < buf.size(); i += step) {
    h ^= uint64_t(buf[i]);
    h *= 1099511628211ull;
  }
  h ^= uint64_t(buf.size());
  return h ? h : 1ull;
}

struct Fm3CarDamageSnapshot {
  bool valid = false;
  uint64_t stable_id = 0u;
  float body_dirt = 0.0f;
  float tyre_dirt = 0.0f;
  float overall_damage = 0.0f;
  uint32_t detached_mask = 0u;
  uint32_t glass_broken_mask = 0u;
  float glass_damage[5]{};
  uint32_t submodel_count = 0u;
};

// Reads FM3 per-part detached/glass/scratch/dirt damage state from CCarModel
// (+1204 dirt, +33668 submodels vector -> CCarSubModel +0 name, +28 detached,
// +29 broken, +30 glass_broken, +256 raw_dmg) with CCar+14336 dirt fallback.
template <typename ReadU32Fn, typename ReadU8Fn, typename ReadF32Fn>
inline bool ReadFm3CarDamageState(uint32_t car_addr, uint32_t car_model_addr, uint64_t stable_id,
                                  ReadU32Fn&& read_u32, ReadU8Fn&& read_u8, ReadF32Fn&& read_f32,
                                  Fm3CarDamageSnapshot& out) {
  out = {};
  out.stable_id = stable_id;
  if (!car_model_addr) return false;

  float dirt = 0.0f;
  if (!read_f32(car_model_addr + kCarModelDirt, dirt) || !std::isfinite(dirt) || dirt < 0.0f ||
      dirt > 4.0f) {
    float car_dirt = 0.0f;
    if (car_addr && read_f32(car_addr + kCarBodyDirt, car_dirt) && std::isfinite(car_dirt) &&
        car_dirt >= 0.0f && car_dirt <= 4.0f) {
      dirt = car_dirt;
    } else {
      dirt = 0.0f;
    }
  }
  out.body_dirt = std::clamp(dirt, 0.0f, 1.0f);
  out.tyre_dirt = out.body_dirt;

  float max_dmg = 0.0f;
  uint32_t detached_mask = 0u;
  uint32_t glass_broken_mask = 0u;
  uint32_t begin = 0u, end = 0u;
  if (read_u32(car_model_addr + kCarModelSubmodelsBegin, begin) &&
      read_u32(car_model_addr + kCarModelSubmodelsEnd, end) && end > begin &&
      ((end - begin) & 7u) == 0u && (end - begin) <= 8u * kCarModelMaxSubmodels) {
    const uint32_t count = (end - begin) >> 3;
    out.submodel_count = count;
    for (uint32_t i = 0u; i < count; ++i) {
      uint32_t part = 0u;
      if (!read_u32(begin + i * 8u, part) || !part) continue;
      std::string pname;
      if (!ReadFm3MsvcString28(part + kCarSubModelName, read_u32, read_u8, pname, 60u)) {
        continue;
      }
      for (char& ch : pname) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      }
      uint8_t det = 0u;
      if (read_u8(part + kCarSubModelIsDetached, det) && det != 0u) {
        if (pname.rfind("bumperf", 0) == 0) detached_mask |= (1u << 0);
        else if (pname.rfind("bumperr", 0) == 0) detached_mask |= (1u << 1);
        else if (pname.rfind("mirrorl", 0) == 0) detached_mask |= (1u << 2);
        else if (pname.rfind("mirrorr", 0) == 0) detached_mask |= (1u << 3);
        else if (pname.rfind("wing", 0) == 0 || pname.rfind("spoiler", 0) == 0) {
          detached_mask |= (1u << 4);
        } else if (pname.rfind("exhaustl", 0) == 0) detached_mask |= (1u << 6);
        else if (pname.rfind("exhaustr", 0) == 0) detached_mask |= (1u << 7);
        else if (pname.rfind("exhaust", 0) == 0) detached_mask |= (1u << 5);
      }

      float raw_dmg = 0.0f;
      if (!read_f32(part + kCarSubModelDamage, raw_dmg) || !std::isfinite(raw_dmg) ||
          raw_dmg < 0.0f || raw_dmg > 100.0f) {
        raw_dmg = 0.0f;
      }
      if (raw_dmg > 0.0f) {
        max_dmg = std::max(max_dmg, std::min(raw_dmg, 1.0f));
      }

      const bool is_glass = pname.rfind("glass", 0) == 0 || pname.rfind("lexan", 0) == 0 ||
                            pname.find("windsh") != std::string::npos;
      if (is_glass) {
        const float gd = std::clamp(1.0f - std::exp(-raw_dmg), 0.0f, 1.0f);
        uint8_t gb = 0u;
        (void)read_u8(part + kCarSubModelIsGlassBroken, gb);
        int pane = -1;
        if (pname == "glassf" || pname == "lexanf" || pname.find("windsh") != std::string::npos) {
          pane = 0;
        } else if (pname == "glassr" || pname == "lexanr") {
          pane = 1;
        } else if (pname.rfind("glassl", 0) == 0 || pname.rfind("lexanl", 0) == 0 ||
                   pname == "glassfl" || pname == "glassrl") {
          pane = 2;
        } else if (pname.rfind("glassr", 0) == 0 || pname.rfind("lexanr", 0) == 0 ||
                   pname == "glassfr" || pname == "glassrr") {
          pane = 3;
        } else if (pname.rfind("glasst", 0) == 0 || pname.rfind("lexant", 0) == 0) {
          pane = 4;
        }
        if (pane >= 0 && pane < 5) {
          out.glass_damage[pane] = std::max(out.glass_damage[pane], gd);
          if (gb != 0u && pane > 0) {
            glass_broken_mask |= (1u << uint32_t(pane));
          }
        }
      }
    }
  }

  out.overall_damage = max_dmg;
  out.detached_mask = detached_mask;
  out.glass_broken_mask = glass_broken_mask;
  out.valid = true;
  return true;
}

// Verified FM3 rearview mirror view-projection builder (sub_827FC5E0, sub_827FC7B8,
// sub_827FBD50, sub_821E3C50):
//   eye = pos + (0, +1.0, 0) - 0.75 * fwd
//   lookDir = -fwd, up = ry, right = rx
//   fovY = 15.0 deg, aspect = 4.5, near = 0.2, far = 5000.0, NO horizontal flip.
inline bool ComputeFm3RearviewMirrorCamera(const double car_pos[3], const float rx[3],
                                           const float ry[3], const float rz[3],
                                           float out_mirror_eye[3], float out_mirror_vp[16]) {
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(car_pos[i]) || !std::isfinite(rx[i]) || !std::isfinite(ry[i]) ||
        !std::isfinite(rz[i])) {
      return false;
    }
  }
  const float me[3] = {
      static_cast<float>(car_pos[0] - double(rz[0]) * double(kMirrorEyeBackOffset)),
      static_cast<float>(car_pos[1] + double(kMirrorEyeUpOffset) -
                         double(rz[1]) * double(kMirrorEyeBackOffset)),
      static_cast<float>(car_pos[2] - double(rz[2]) * double(kMirrorEyeBackOffset)),
  };
  out_mirror_eye[0] = me[0];
  out_mirror_eye[1] = me[1];
  out_mirror_eye[2] = me[2];

  const float mf[3] = {-rz[0], -rz[1], -rz[2]};
  const float mr[3] = {rx[0], rx[1], rx[2]};
  const float mu[3] = {ry[0], ry[1], ry[2]};

  const float f_y = 1.0f / std::tan(kMirrorFovYRad * 0.5f);
  const float f_x = f_y / kMirrorAspect;  // No horizontal flip in projection (cam+268 == 0).
  const float qz = kMirrorNear / (kMirrorFar - kMirrorNear);

  const float dot_r = -(mr[0] * me[0] + mr[1] * me[1] + mr[2] * me[2]);
  const float dot_u = -(mu[0] * me[0] + mu[1] * me[1] + mu[2] * me[2]);
  const float dot_f = -(mf[0] * me[0] + mf[1] * me[1] + mf[2] * me[2]);
  const float mv[16] = {
      mr[0], mu[0], mf[0], 0.0f,
      mr[1], mu[1], mf[1], 0.0f,
      mr[2], mu[2], mf[2], 0.0f,
      dot_r, dot_u, dot_f, 1.0f,
  };
  float mp[16]{};
  mp[0] = f_x;
  mp[5] = -f_y;
  mp[10] = -qz;
  mp[11] = 1.0f;
  mp[14] = kMirrorFar * qz;
  for (int col = 0; col < 4; ++col) {
    for (int row = 0; row < 4; ++row) {
      float s = 0.0f;
      for (int k = 0; k < 4; ++k) s += mp[k * 4 + row] * mv[col * 4 + k];
      out_mirror_vp[col * 4 + row] = s;
    }
  }
  return true;
}

struct Fm3ShowroomSteerAngles {
  bool valid = false;
  bool has_front_steer[2]{false, false};
  bool has_steer_wheel = false;
  float front_steer_rad[2]{0.0f, 0.0f};  // FL=0, FR=1 (radians, matches sub_8230E660 / wa+44 sign)
  float steer_wheel_rad = 0.0f;          // pres+4640 (radians, written by vt[29] 0x825910E8)
};

// Extracts guest-authoritative front-wheel steer angles and steering-wheel angle from
// CCarPresentation in showroom mode (verified against sub_8230E880, sub_8230E660,
// sub_8230F168, vt[25] 0x821FC6C0, vt[29] 0x825910E8 -> sub_8258F250):
//   - pres+912 holds M_4368 * M_chassis_in, where M_4368 = diag(1, 1, -1, 1) negates row 2.
//   - pres+144+w*64 holds M_4368 * M_wheel_in, where M_wheel_in applies sub_8230E660
//     row0 = (cos(theta), 0, -sin(theta)), row2 = (sin(theta), 0, cos(theta)) before chassis.
//   - Because M_4368 left-multiplies row 2 by -1 on both matrices:
//       dot(wrx, crx) = cos(theta), dot(wrx, crz_912) = +sin(theta)
//     so theta = atan2(dot(wrx, crz_912), dot(wrx, crx)) is invariant to wheel spin & yaw.
template <typename ReadF32Fn>
inline bool ReadFm3PresentationSteerAngles(uint32_t pres_addr, ReadF32Fn&& read_f32,
                                           Fm3ShowroomSteerAngles& out) {
  out = {};
  if (!pres_addr) return false;

  float crx[3]{};
  float crz[3]{};
  for (int i = 0; i < 3; ++i) {
    if (!read_f32(pres_addr + kCarPresChassisXformFlipped + uint32_t(i * 4), crx[i]) ||
        !std::isfinite(crx[i])) {
      return false;
    }
    if (!read_f32(pres_addr + kCarPresChassisXformFlipped + 32u + uint32_t(i * 4), crz[i]) ||
        !std::isfinite(crz[i])) {
      return false;
    }
  }
  const float crx_len2 = crx[0] * crx[0] + crx[1] * crx[1] + crx[2] * crx[2];
  const float crz_len2 = crz[0] * crz[0] + crz[1] * crz[1] + crz[2] * crz[2];
  if (crx_len2 < 0.25f || crx_len2 > 4.0f || crz_len2 < 0.25f || crz_len2 > 4.0f) {
    return false;
  }

  for (int w = 0; w < 2; ++w) {
    const uint32_t wbase = pres_addr + kCarPresWheelXformBase + uint32_t(w) * kCarPresWheelXformStride;
    float wrx[3]{};
    bool ok = true;
    for (int i = 0; i < 3; ++i) {
      if (!read_f32(wbase + uint32_t(i * 4), wrx[i]) || !std::isfinite(wrx[i])) {
        ok = false;
        break;
      }
    }
    if (!ok) continue;
    const float wrx_len2 = wrx[0] * wrx[0] + wrx[1] * wrx[1] + wrx[2] * wrx[2];
    if (wrx_len2 < 0.25f || wrx_len2 > 4.0f) continue;

    const float cos_t = wrx[0] * crx[0] + wrx[1] * crx[1] + wrx[2] * crx[2];
    const float sin_t = wrx[0] * crz[0] + wrx[1] * crz[1] + wrx[2] * crz[2];
    const float theta = std::atan2(sin_t, cos_t);
    if (std::isfinite(theta) && std::fabs(theta) <= kMaxShowroomSteerRad) {
      out.front_steer_rad[w] = theta;
      out.has_front_steer[w] = true;
    }
  }

  float sw_rad = 0.0f;
  if (read_f32(pres_addr + kCarPresSteerWheelRad, sw_rad) && std::isfinite(sw_rad) &&
      std::fabs(sw_rad) <= kMaxShowroomSteerWheelRad) {
    out.steer_wheel_rad = sw_rad;
    out.has_steer_wheel = true;
  }

  out.valid = out.has_front_steer[0] || out.has_front_steer[1] || out.has_steer_wheel;
  return out.valid;
}

enum class Fm3RaceSteerWheelSource : uint8_t {
  kZero = 0,
  kCarField = 1,
  kPresentationField = 2,
  kControlFallback = 3,
};

// Reads FM3's authoritative race steering wheel angle from CCar+14496 (computed by
// sub_822091F8 and pushed by sub_821F93D8 into CCarPresentation->vt[29] / pres+4640),
// falling back to pres+4640 and finally clamped SCarControls.steer * (pi/2).
template <typename ReadF32Fn>
inline float ReadFm3RaceSteerWheelRad(uint32_t car_addr, uint32_t pres_addr,
                                      float steer_in_fallback, ReadF32Fn&& read_f32,
                                      Fm3RaceSteerWheelSource* out_source = nullptr) {
  constexpr float kHalfPi = 1.5707963f;
  float v = 0.0f;
  if (car_addr && read_f32(car_addr + kCarSteerWheelRad, v) && std::isfinite(v) &&
      std::fabs(v) <= kMaxShowroomSteerWheelRad) {
    if (out_source) *out_source = Fm3RaceSteerWheelSource::kCarField;
    return v;
  }
  if (pres_addr && read_f32(pres_addr + kCarPresSteerWheelRad, v) && std::isfinite(v) &&
      std::fabs(v) <= kMaxShowroomSteerWheelRad) {
    if (out_source) *out_source = Fm3RaceSteerWheelSource::kPresentationField;
    return v;
  }
  if (std::isfinite(steer_in_fallback)) {
    if (out_source) *out_source = Fm3RaceSteerWheelSource::kControlFallback;
    return std::clamp(steer_in_fallback, -1.0f, 1.0f) * kHalfPi;
  }
  if (out_source) *out_source = Fm3RaceSteerWheelSource::kZero;
  return 0.0f;
}

}  // namespace fm3_car_c4
}  // namespace cobalt::native_renderer::forzatech_bridge
