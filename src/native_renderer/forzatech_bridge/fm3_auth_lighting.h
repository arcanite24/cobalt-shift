#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>

#include <shift/forzatech_render_hud_types.h>

namespace cobalt::native_renderer::forzatech_bridge {

// Verified FM3 UC v0.0.0.8 (4D53084D) main-view constant block offsets in
// sub_82AF4AA8 (CTrackPresentation::Render, r1+416) -> sub_827BA1A8 (r4=blk).
struct Fm3LightingBlockLayout {
  static constexpr uint32_t kBlkDarkColorC247 = 448u;        // CPresentation+5040 (DarkColor)
  static constexpr uint32_t kBlkLightColorC248 = 464u;       // CPresentation+5056 (LightColor)
  static constexpr uint32_t kBlkTimeC249X = 480u;            // *(CPresentation+5840)
  static constexpr uint32_t kBlkSkyGainC249Y = 484u;         // CPresentation+5088 (skyGain)
  static constexpr uint32_t kBlkSkyScaleC222X = 488u;        // CPresentation+5092 (skyScale)
  static constexpr uint32_t kBlkCubeSkyGainC222Y = 492u;     // CPresentation+5096 (cubeSkyGain)
  static constexpr uint32_t kBlkCubeSkyScaleC222Z = 496u;    // CPresentation+5100 (cubeSkyScale)
  static constexpr uint32_t kBlkBrightnessScaleC249Z = 500u; // L+532 * *(track+7480)
  static constexpr uint32_t kBlkGlobalSpecC249W = 504u;      // L+372 (GlobalSpecularLevel)
  static constexpr uint32_t kBlkSunDirC250 = 512u;           // -CPresentation->vtable[58] (unit vec toward sun)
  static constexpr uint32_t kBlkSunColorC251 = 528u;         // CPresentation+4960 (sun/dir light color)
  static constexpr uint32_t kBlkLightAmbientC221 = 544u;     // CPresentation+4976 (LightAmbient)
  static constexpr uint32_t kBlkFogConstsC241 = 560u;        // sub_82AF77D0 VS c241 {start, slope, min, max}
  static constexpr uint32_t kBlkFogColorC242 = 576u;         // sub_82AF77D0 PS c242 {r, g, b, 1.0}
  static constexpr uint32_t kBlkRoadSpecC223 = 592u;         // L+536..548 {RoadSpec, RoadSpec2, RoadSkid, RoadSkid2}
  static constexpr uint32_t kBlkRoadGlossC224 = 608u;        // L+552..564 {RoadGloss, RoadGloss2, LmDark, LmLight}
  static constexpr uint32_t kBlkMinSize = 624u;

  static constexpr uint32_t kViewPassTypeOfs = 444u;         // CPresentationView+444 (3=main, 2=mirror, 0/1=refl)
  static constexpr uint32_t kViewPassMainCamera = 3u;
  static constexpr uint32_t kRenderFlagsFogMask = 0x33u;     // sub_82AF4AA8 (r25 & 51) != 0 enables fog eval

  static constexpr uint32_t kTrackLightingOfs = 16u;         // L = track + 16 (CTrackPresentation slot 11)
  static constexpr uint32_t kTrackLightmapParamsOfs = 768u;  // L + 768 = TrackLightMapParams (track + 784)
  static constexpr uint32_t kTrackStaticShadowOfs = 336u;    // L + 336 = StaticShadowColor (track + 352)

  // Verified FM3 track.sh SH lighting grid (sub_828418C0 -> sub_8283BC00 -> sub_8283BA20 ->
  // sub_8283B8C8 -> sub_8283AEA8 -> sub_8283AD40):
  //   track + 1248: embedded CTrackShGrid
  //     +88: u32 num_probes_per_entry (clamped <= 1)
  //     +92: u32 num_sh_bands (clamped <= 4; 4 = L0 + L1)
  //     +96: u32 version_or_header
  //     +108: std::vector<Entry80B> (+12 begin = track+1368, +16 end = track+1372)
  //       Entry80B: +0..+15 float4 probe_pos, +16..+31 float4 header,
  //                 +32..+79 12x f32 BE (sh_l1_r[4], sh_l1_g[4], sh_l1_b[4])
  static constexpr uint32_t kTrackShOfs = 1248u;
  static constexpr uint32_t kShNumProbesOfs = 88u;
  static constexpr uint32_t kShNumBandsOfs = 92u;
  static constexpr uint32_t kShEntriesVecBeginOfs = 120u;    // 108 + 12
  static constexpr uint32_t kShEntriesVecEndOfs = 124u;      // 108 + 16
  static constexpr uint32_t kShEntryStride = 80u;
  static constexpr uint32_t kShEntryCoeffsOfs = 32u;
  static constexpr uint32_t kShMaxEntries = 8192u;
};

struct Fm3ObservedAuthLighting {
  ShiftAuthLightingState state{};
  float c222_sky_scale[4]{};
  float c223_road_spec[4]{};
  float c247_dark_color[4]{};
  float track_lightmap_params[4]{};
  float sh_l1_r[4]{};
  float sh_l1_g[4]{};
  float sh_l1_b[4]{};
  bool has_track_lightmap_params = false;
  bool has_sh_l1 = false;
  uint32_t track_addr = 0u;
  uint32_t ctx_addr = 0u;
  uint64_t track_gen = 0u;
  uint64_t vdswap_seq = 0u;
  uint64_t seq = 0u;
};

namespace detail {

inline float ReadBeF32Bytes(const uint8_t* p) {
  const uint32_t be = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
                      (uint32_t(p[2]) << 8) | uint32_t(p[3]);
  float f = 0.0f;
  std::memcpy(&f, &be, sizeof(f));
  return f;
}

inline void ReadBeF32x4(const uint8_t* base, uint32_t ofs, float dst[4]) {
  for (uint32_t i = 0; i < 4u; ++i) {
    dst[i] = ReadBeF32Bytes(base + ofs + i * 4u);
  }
}

inline bool Finite3(const float v[3]) {
  return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

inline bool Finite4(const float v[4]) {
  return Finite3(v) && std::isfinite(v[3]);
}

inline bool RgbInRange(const float v[3]) {
  return Finite3(v) &&
         v[0] >= -0.01f && v[0] <= 100.0f &&
         v[1] >= -0.01f && v[1] <= 100.0f &&
         v[2] >= -0.01f && v[2] <= 100.0f;
}

}  // namespace detail

// True iff this CTrackPresentation::Render (sub_82AF4AA8) invocation is a main-camera
// world pass with live fog evaluation (excludes rearview mirror, cubemap reflections,
// and the render_flags == 8 zero-fog sub-pass).
inline bool IsMainViewAuthLightingPass(uint32_t view_pass_type, uint32_t render_flags) {
  return (view_pass_type == Fm3LightingBlockLayout::kViewPassMainCamera) &&
         ((render_flags & Fm3LightingBlockLayout::kRenderFlagsFogMask) != 0u);
}

// Validates a packed ShiftAuthLightingState against both FM3 retail invariants and
// shift-engine's apply_guest_auth_lighting() contract.
inline bool IsValidFm3AuthLightingState(const ShiftAuthLightingState& s) {
  if (s.valid == 0u) return false;
  if (!detail::Finite3(s.sun_dir) || !detail::Finite4(s.sun_color) ||
      !detail::Finite4(s.amb_color) || !detail::Finite4(s.sky_color) ||
      !detail::Finite4(s.ground_color) || !detail::Finite4(s.fog_consts) ||
      !detail::Finite4(s.fog_color) || !detail::Finite4(s.fog_consts2) ||
      !detail::Finite4(s.fog_color2) || !detail::Finite4(s.emissive_switch) ||
      !detail::Finite4(s.v2_lightmap_col2) || !detail::Finite4(s.road_spec_params2) ||
      !detail::Finite4(s.time_gain)) {
    return false;
  }
  const float slen = std::sqrt(s.sun_dir[0] * s.sun_dir[0] +
                               s.sun_dir[1] * s.sun_dir[1] +
                               s.sun_dir[2] * s.sun_dir[2]);
  if (slen < 0.5f || slen > 1.5f) return false;
  if (s.fog_consts[3] < 0.0f) return false;
  if (s.fog_consts2[1] <= s.fog_consts2[0]) return false;
  if (s.fog_color2[3] < 1.0f) return false;
  if (s.time_gain[3] < 0.0f) return false;
  if (!detail::RgbInRange(s.sun_color) || !detail::RgbInRange(s.amb_color) ||
      !detail::RgbInRange(s.sky_color) || !detail::RgbInRange(s.ground_color) ||
      !detail::RgbInRange(s.fog_color) || !detail::RgbInRange(s.fog_color2) ||
      !detail::RgbInRange(s.v2_lightmap_col2)) {
    return false;
  }
  return true;
}

// Extracts and validates FM3's live main-view c221..c251 constant bank from the
// big-endian sub_827BA1A8 constant block (r4 = blk, >= 624 bytes).
// Rejects any NaN/Inf/out-of-range/corrupted registers loudly (Zero Silent Fallbacks).
inline bool ExtractFm3AuthLightingFromBlock(const uint8_t* be_blk_bytes,
                                            size_t blk_size,
                                            const uint8_t* be_track_lightmap_16,
                                            Fm3ObservedAuthLighting& out) {
  out = {};
  if (!be_blk_bytes || blk_size < Fm3LightingBlockLayout::kBlkMinSize) return false;

  float c221[4]{}, c223[4]{}, c224[4]{}, vc241[4]{}, c242[4]{};
  float c247[4]{}, c248[4]{}, c250[4]{}, c251[4]{};
  detail::ReadBeF32x4(be_blk_bytes, Fm3LightingBlockLayout::kBlkLightAmbientC221, c221);
  detail::ReadBeF32x4(be_blk_bytes, Fm3LightingBlockLayout::kBlkRoadSpecC223, c223);
  detail::ReadBeF32x4(be_blk_bytes, Fm3LightingBlockLayout::kBlkRoadGlossC224, c224);
  detail::ReadBeF32x4(be_blk_bytes, Fm3LightingBlockLayout::kBlkFogConstsC241, vc241);
  detail::ReadBeF32x4(be_blk_bytes, Fm3LightingBlockLayout::kBlkFogColorC242, c242);
  detail::ReadBeF32x4(be_blk_bytes, Fm3LightingBlockLayout::kBlkDarkColorC247, c247);
  detail::ReadBeF32x4(be_blk_bytes, Fm3LightingBlockLayout::kBlkLightColorC248, c248);
  detail::ReadBeF32x4(be_blk_bytes, Fm3LightingBlockLayout::kBlkSunDirC250, c250);
  detail::ReadBeF32x4(be_blk_bytes, Fm3LightingBlockLayout::kBlkSunColorC251, c251);

  float c222[4]{
      detail::ReadBeF32Bytes(be_blk_bytes + Fm3LightingBlockLayout::kBlkSkyScaleC222X),
      detail::ReadBeF32Bytes(be_blk_bytes + Fm3LightingBlockLayout::kBlkCubeSkyGainC222Y),
      detail::ReadBeF32Bytes(be_blk_bytes + Fm3LightingBlockLayout::kBlkCubeSkyScaleC222Z),
      0.0f,
  };
  float c249[4]{
      detail::ReadBeF32Bytes(be_blk_bytes + Fm3LightingBlockLayout::kBlkTimeC249X),
      detail::ReadBeF32Bytes(be_blk_bytes + Fm3LightingBlockLayout::kBlkSkyGainC249Y),
      detail::ReadBeF32Bytes(be_blk_bytes + Fm3LightingBlockLayout::kBlkBrightnessScaleC249Z),
      detail::ReadBeF32Bytes(be_blk_bytes + Fm3LightingBlockLayout::kBlkGlobalSpecC249W),
  };

  if (!detail::Finite4(c222) || !detail::Finite4(c223)) return false;

  // Sanitize c250.w: FM3's vtable[58] returns a 3-vector and leaves lane w uninitialized.
  c250[3] = 0.0f;

  ShiftAuthLightingState s{};
  s.valid = 1u;
  std::memcpy(s.sun_dir, c250, sizeof(s.sun_dir));
  std::memcpy(s.sun_color, c251, sizeof(s.sun_color));
  std::memcpy(s.amb_color, c221, sizeof(s.amb_color));
  // FM3 tracks/studios have no FH1 hemisphere c196/c197 pair: populate sky_color from
  // LightAmbient (c221) and ground_color from DarkColor (c247) so both hemisphere and
  // lightmap consumers receive verified retail track colors.
  std::memcpy(s.sky_color, c221, sizeof(s.sky_color));
  std::memcpy(s.ground_color, c247, sizeof(s.ground_color));
  std::memcpy(s.fog_consts, vc241, sizeof(s.fog_consts));
  std::memcpy(s.fog_color, c242, sizeof(s.fog_color));
  // FM3 atmospheric fog is linear-clamped into c242 without height fade or sun scatter:
  // neutral c214/c215 values keep eval_retail_world_fog() exact while satisfying ABI bounds.
  s.fog_consts2[0] = 0.0f;
  s.fog_consts2[1] = 1.0f;
  s.fog_consts2[2] = 0.0f;
  s.fog_consts2[3] = 1.0f;
  s.fog_color2[0] = c242[0];
  s.fog_color2[1] = c242[1];
  s.fog_color2[2] = c242[2];
  s.fog_color2[3] = 10000.0f;
  // Static baked daytime circuits & UI studios (headlights/emissive threshold = 0).
  s.emissive_switch[0] = 0.0f;
  s.emissive_switch[1] = 0.0f;
  s.emissive_switch[2] = 1.0f;
  s.emissive_switch[3] = 0.0f;
  std::memcpy(s.v2_lightmap_col2, c248, sizeof(s.v2_lightmap_col2));
  std::memcpy(s.road_spec_params2, c224, sizeof(s.road_spec_params2));
  std::memcpy(s.time_gain, c249, sizeof(s.time_gain));
  // Render ABI v25: live FM3 c247 (DarkColor), c222 (SkyScale), c223 (RoadSpecularParams1),
  // and optional TrackLightMapParams (L+768) + track.sh L0+L1 SH probe.
  s.v2_lightmap_col1[0] = c247[0];
  s.v2_lightmap_col1[1] = c247[1];
  s.v2_lightmap_col1[2] = c247[2];
  s.v2_lightmap_col1[3] = 1.0f;
  s.sky_scale[0] = c222[0];
  s.sky_scale[1] = c222[1];
  s.sky_scale[2] = c222[2];
  s.sky_scale[3] = 1.0f;
  std::memcpy(s.road_spec_params1, c223, sizeof(s.road_spec_params1));
  if (be_track_lightmap_16) {
    float lm[4]{};
    detail::ReadBeF32x4(be_track_lightmap_16, 0u, lm);
    if (detail::Finite4(lm)) {
      std::memcpy(out.track_lightmap_params, lm, sizeof(out.track_lightmap_params));
      out.has_track_lightmap_params = true;
      s.track_lightmap_params[0] = lm[0];
      s.track_lightmap_params[1] = lm[1];
      s.track_lightmap_params[2] = lm[2];
      s.track_lightmap_params[3] = 1.0f;
    }
  }

  if (!IsValidFm3AuthLightingState(s)) return false;

  out.state = s;
  std::memcpy(out.c222_sky_scale, c222, sizeof(out.c222_sky_scale));
  std::memcpy(out.c223_road_spec, c223, sizeof(out.c223_road_spec));
  std::memcpy(out.c247_dark_color, c247, sizeof(out.c247_dark_color));
  return true;
}

// Extracts verified L0+L1 SH coefficients (sh_l1_r/g/b[4]) from FM3's loaded track.sh
// probe vector at CTrackPresentation + 1248 (sub_828418C0 -> sub_8283BA20 -> sub_8283B8C8 ->
// sub_8283AEA8 -> sub_8283AD40). Picks the nearest probe to query_pos when provided, or probe 0
// otherwise. Rejects invalid band counts or non-finite/out-of-range SH coefficients loudly.
template <typename ReadU32Fn, typename ReadF32Fn>
inline bool ExtractFm3TrackShL1(uint32_t track_addr, const float query_pos[3],
                                ReadU32Fn&& read_u32, ReadF32Fn&& read_f32,
                                float out_sh_r[4], float out_sh_g[4], float out_sh_b[4]) {
  for (int i = 0; i < 4; ++i) {
    out_sh_r[i] = out_sh_g[i] = out_sh_b[i] = 0.0f;
  }
  if (track_addr < 0x00010000u || track_addr >= 0xE0000000u) return false;

  const uint32_t sh_base = track_addr + Fm3LightingBlockLayout::kTrackShOfs;
  uint32_t num_probes = 0u, num_bands = 0u, vec_begin = 0u, vec_end = 0u;
  if (!read_u32(sh_base + Fm3LightingBlockLayout::kShNumProbesOfs, num_probes) ||
      !read_u32(sh_base + Fm3LightingBlockLayout::kShNumBandsOfs, num_bands) ||
      !read_u32(sh_base + Fm3LightingBlockLayout::kShEntriesVecBeginOfs, vec_begin) ||
      !read_u32(sh_base + Fm3LightingBlockLayout::kShEntriesVecEndOfs, vec_end)) {
    return false;
  }
  if (num_probes == 0u || num_probes > 1u || num_bands != 4u) return false;
  if (vec_begin < 0x00010000u || vec_begin >= 0xE0000000u || vec_end <= vec_begin) return false;
  if (((vec_end - vec_begin) % Fm3LightingBlockLayout::kShEntryStride) != 0u) return false;

  const uint32_t count = (vec_end - vec_begin) / Fm3LightingBlockLayout::kShEntryStride;
  if (count == 0u || count > Fm3LightingBlockLayout::kShMaxEntries) return false;

  uint32_t best_idx = 0u;
  if (query_pos && detail::Finite3(query_pos) && count > 1u) {
    float best_d2 = 1e30f;
    for (uint32_t i = 0u; i < count; ++i) {
      const uint32_t entry = vec_begin + i * Fm3LightingBlockLayout::kShEntryStride;
      float px = 0.0f, py = 0.0f, pz = 0.0f;
      if (!read_f32(entry + 0u, px) || !read_f32(entry + 4u, py) || !read_f32(entry + 8u, pz)) {
        continue;
      }
      if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz)) continue;
      const float dx = px - query_pos[0];
      const float dy = py - query_pos[1];
      const float dz = pz - query_pos[2];
      const float d2 = dx * dx + dy * dy + dz * dz;
      if (d2 < best_d2) {
        best_d2 = d2;
        best_idx = i;
      }
    }
  }

  const uint32_t coeffs_addr =
      vec_begin + best_idx * Fm3LightingBlockLayout::kShEntryStride +
      Fm3LightingBlockLayout::kShEntryCoeffsOfs;
  float r[4]{}, g[4]{}, b[4]{};
  for (uint32_t k = 0u; k < 4u; ++k) {
    if (!read_f32(coeffs_addr + (0u + k) * 4u, r[k]) ||
        !read_f32(coeffs_addr + (4u + k) * 4u, g[k]) ||
        !read_f32(coeffs_addr + (8u + k) * 4u, b[k])) {
      return false;
    }
  }
  if (!detail::Finite4(r) || !detail::Finite4(g) || !detail::Finite4(b)) return false;
  for (int k = 0; k < 4; ++k) {
    if (std::fabs(r[k]) > 100.0f || std::fabs(g[k]) > 100.0f || std::fabs(b[k]) > 100.0f) {
      return false;
    }
  }
  std::memcpy(out_sh_r, r, sizeof(r));
  std::memcpy(out_sh_g, g, sizeof(g));
  std::memcpy(out_sh_b, b, sizeof(b));
  return true;
}

// Stale-track and stale-frame guard: rejects lighting snapshotted on a previous track/studio
// generation or more than max_stale_frames behind the current VdSwap sequence.
inline bool ValidateFm3AuthLightingForFrame(const Fm3ObservedAuthLighting& obs,
                                            uint64_t current_track_gen,
                                            uint64_t current_vdswap_seq,
                                            uint64_t max_stale_frames = 30u) {
  if (obs.seq == 0u || !IsValidFm3AuthLightingState(obs.state)) return false;
  if (obs.track_gen != current_track_gen) return false;
  if (current_vdswap_seq > obs.vdswap_seq + max_stale_frames) return false;
  return true;
}

class Fm3AuthLightingStore {
 public:
  void Publish(const Fm3ObservedAuthLighting& obs) {
    if (!IsValidFm3AuthLightingState(obs.state)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (obs.track_gen < invalidated_track_gen_) return;
    current_ = obs;
    current_.seq = ++seq_;
  }

  void InvalidateForTrackSwitch(uint64_t new_track_gen) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (new_track_gen > invalidated_track_gen_) {
      invalidated_track_gen_ = new_track_gen;
    }
    current_ = {};
  }

  bool SnapshotForFrame(uint64_t current_track_gen,
                        uint64_t current_vdswap_seq,
                        Fm3ObservedAuthLighting& out,
                        uint64_t max_stale_frames = 30u) const {
    Fm3ObservedAuthLighting copy{};
    {
      std::lock_guard<std::mutex> lock(mutex_);
      copy = current_;
    }
    if (!ValidateFm3AuthLightingForFrame(copy, current_track_gen, current_vdswap_seq,
                                         max_stale_frames)) {
      out = {};
      return false;
    }
    out = copy;
    return true;
  }

 private:
  mutable std::mutex mutex_;
  Fm3ObservedAuthLighting current_{};
  uint64_t seq_ = 0u;
  uint64_t invalidated_track_gen_ = 0u;
};

}  // namespace cobalt::native_renderer::forzatech_bridge
