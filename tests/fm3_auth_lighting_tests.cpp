#include "native_renderer/forzatech_bridge/fm3_auth_lighting.h"

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <vector>

namespace {

using cobalt::native_renderer::forzatech_bridge::ExtractFm3AuthLightingFromBlock;
using cobalt::native_renderer::forzatech_bridge::ExtractFm3TrackShL1;
using cobalt::native_renderer::forzatech_bridge::Fm3AuthLightingStore;
using cobalt::native_renderer::forzatech_bridge::Fm3LightingBlockLayout;
using cobalt::native_renderer::forzatech_bridge::Fm3ObservedAuthLighting;
using cobalt::native_renderer::forzatech_bridge::IsMainViewAuthLightingPass;
using cobalt::native_renderer::forzatech_bridge::ValidateFm3AuthLightingForFrame;

int g_failures = 0;

void Expect(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

void ExpectNear(float a, float b, float eps, const char* msg) {
  if (!std::isfinite(a) || !std::isfinite(b) || std::fabs(a - b) > eps) {
    std::fprintf(stderr, "FAIL: %s (got %.6g, expected %.6g)\n", msg, a, b);
    ++g_failures;
  }
}

void WriteBeF32(uint8_t* dst, float v) {
  uint32_t bits = 0u;
  std::memcpy(&bits, &v, sizeof(bits));
  dst[0] = uint8_t((bits >> 24) & 0xFFu);
  dst[1] = uint8_t((bits >> 16) & 0xFFu);
  dst[2] = uint8_t((bits >> 8) & 0xFFu);
  dst[3] = uint8_t(bits & 0xFFu);
}

void WriteBeF32x4(std::vector<uint8_t>& buf, uint32_t ofs, float x, float y, float z, float w) {
  WriteBeF32(buf.data() + ofs + 0u, x);
  WriteBeF32(buf.data() + ofs + 4u, y);
  WriteBeF32(buf.data() + ofs + 8u, z);
  WriteBeF32(buf.data() + ofs + 12u, w);
}

// Verified live Xenos c221..c251 bank from CrownJewel/ribbon_04 (C0 bundle frame_1770 draw #618).
std::vector<uint8_t> MakeCrownJewelBlock() {
  std::vector<uint8_t> blk(Fm3LightingBlockLayout::kBlkMinSize, 0u);
  WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkDarkColorC247, 0.14f, 0.14f, 0.18f, 0.0f);
  WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkLightColorC248, 1.58f, 1.57f, 1.50f, 1.0f);
  WriteBeF32(blk.data() + Fm3LightingBlockLayout::kBlkTimeC249X, 9.21375f);
  WriteBeF32(blk.data() + Fm3LightingBlockLayout::kBlkSkyGainC249Y, 0.10f);
  WriteBeF32(blk.data() + Fm3LightingBlockLayout::kBlkSkyScaleC222X, 1.0f);
  WriteBeF32(blk.data() + Fm3LightingBlockLayout::kBlkCubeSkyGainC222Y, 0.0f);
  WriteBeF32(blk.data() + Fm3LightingBlockLayout::kBlkCubeSkyScaleC222Z, 0.0f);
  WriteBeF32(blk.data() + Fm3LightingBlockLayout::kBlkBrightnessScaleC249Z, 0.0f);
  WriteBeF32(blk.data() + Fm3LightingBlockLayout::kBlkGlobalSpecC249W, 1.0f);
  WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkSunDirC250, -0.71414f, 0.68036f, 0.16464f, 0.03866f);
  WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkSunColorC251, 1.0f, 1.0f, 1.0f, 1.0f);
  WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkLightAmbientC221, 0.32f, 0.37f, 0.45f, 1.0f);
  WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkFogConstsC241, 79.93736f, 0.00009f, 0.00001f, 0.12994f);
  WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkFogColorC242, 0.43008f, 0.61009f, 0.80004f, 1.0f);
  WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkRoadSpecC223, 0.20f, 0.20f, 0.001f, 0.80f);
  WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkRoadGlossC224, 60.0f, 5.0f, 0.40f, 0.65f);
  return blk;
}

void TestCrownJewelExtraction() {
  const auto blk = MakeCrownJewelBlock();
  std::vector<uint8_t> lm_bytes(16u, 0u);
  WriteBeF32x4(lm_bytes, 0u, 0.301f, 0.501f, 0.0f, 0.0f);

  Fm3ObservedAuthLighting obs{};
  Expect(ExtractFm3AuthLightingFromBlock(blk.data(), blk.size(), lm_bytes.data(), obs),
         "CrownJewel live Xenos c221..c251 block must extract cleanly");
  Expect(obs.state.valid == 1u, "state.valid must be 1");
  ExpectNear(obs.state.sun_dir[0], -0.71414f, 1e-5f, "c250.x sun_dir");
  ExpectNear(obs.state.sun_dir[1], 0.68036f, 1e-5f, "c250.y sun_dir");
  ExpectNear(obs.state.sun_dir[2], 0.16464f, 1e-5f, "c250.z sun_dir");
  ExpectNear(obs.state.sun_dir[3], 0.0f, 1e-6f, "c250.w must be sanitized to 0");
  ExpectNear(obs.state.sun_color[0], 1.0f, 1e-5f, "c251.r sun_color");
  ExpectNear(obs.state.amb_color[0], 0.32f, 1e-5f, "c221.r amb_color");
  ExpectNear(obs.state.amb_color[1], 0.37f, 1e-5f, "c221.g amb_color");
  ExpectNear(obs.state.amb_color[2], 0.45f, 1e-5f, "c221.b amb_color");
  ExpectNear(obs.state.ground_color[0], 0.14f, 1e-5f, "c247.r dark_color -> ground_color");
  ExpectNear(obs.state.v2_lightmap_col2[0], 1.58f, 1e-5f, "c248.r light_color -> v2_lightmap_col2");
  ExpectNear(obs.state.fog_consts[0], 79.93736f, 1e-4f, "vc241.x fog_start");
  ExpectNear(obs.state.fog_consts[3], 0.12994f, 1e-5f, "vc241.w fog_max");
  ExpectNear(obs.state.fog_color[0], 0.43008f, 1e-5f, "c242.r fog_color");
  ExpectNear(obs.state.fog_color[2], 0.80004f, 1e-5f, "c242.b fog_color");
  ExpectNear(obs.state.road_spec_params2[0], 60.0f, 1e-4f, "c224.x road_gloss");
  ExpectNear(obs.state.time_gain[0], 9.21375f, 1e-4f, "c249.x time");
  ExpectNear(obs.state.time_gain[3], 1.0f, 1e-5f, "c249.w global_spec");
  Expect(obs.state.fog_consts2[1] > obs.state.fog_consts2[0], "neutral fog_consts2 bounds");
  Expect(obs.state.fog_color2[3] >= 1.0f, "neutral fog_color2 rampup >= 1");
  Expect(obs.has_track_lightmap_params, "TrackLightMapParams extracted");
  ExpectNear(obs.track_lightmap_params[0], 0.301f, 1e-5f, "L+768.x");
  ExpectNear(obs.state.v2_lightmap_col1[0], 0.14f, 1e-5f, "ABI v25 v2_lightmap_col1.r");
  ExpectNear(obs.state.v2_lightmap_col1[3], 1.0f, 1e-5f, "ABI v25 v2_lightmap_col1.w valid");
  ExpectNear(obs.state.sky_scale[0], obs.c222_sky_scale[0], 1e-5f, "ABI v25 sky_scale.x");
  ExpectNear(obs.state.sky_scale[3], 1.0f, 1e-5f, "ABI v25 sky_scale.w valid");
  ExpectNear(obs.state.road_spec_params1[0], obs.c223_road_spec[0], 1e-5f, "ABI v25 road_spec_params1.x");
  ExpectNear(obs.state.track_lightmap_params[0], 0.301f, 1e-5f, "ABI v25 track_lightmap_params.x");
  ExpectNear(obs.state.track_lightmap_params[3], 1.0f, 1e-5f, "ABI v25 track_lightmap_params.w valid");
}

void TestShowroomAndStudioTracks() {
  // UITrack (C0 bundle frame_700 draw #204) with uninitialized huge c250.w.
  auto blk = MakeCrownJewelBlock();
  WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkSunDirC250, -0.71414f, 0.68036f, 0.16464f, -2.01e29f);
  WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkFogConstsC241, 62.61478f, 0.00008f, 0.00193f, 0.25978f);
  WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkFogColorC242, 0.45318f, 0.63511f, 0.81159f, 1.0f);
  WriteBeF32(blk.data() + Fm3LightingBlockLayout::kBlkTimeC249X, 21.66009f);

  Fm3ObservedAuthLighting obs{};
  Expect(ExtractFm3AuthLightingFromBlock(blk.data(), blk.size(), nullptr, obs),
         "UITrack showroom block with uninitialized c250.w must extract cleanly");
  ExpectNear(obs.state.sun_dir[3], 0.0f, 1e-6f, "UITrack c250.w sanitized");
  ExpectNear(obs.state.fog_consts[0], 62.61478f, 1e-4f, "UITrack vc241.x");

  // UIWhite / UIupgrades studio with fog disabled (vc241 = c242 = 0).
  WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkFogConstsC241, 0.0f, 0.0f, 0.0f, 0.0f);
  WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkFogColorC242, 0.0f, 0.0f, 0.0f, 0.0f);
  Expect(ExtractFm3AuthLightingFromBlock(blk.data(), blk.size(), nullptr, obs),
         "UIWhite fog-disabled studio must extract cleanly");
  ExpectNear(obs.state.fog_consts[3], 0.0f, 1e-6f, "UIWhite fog_max == 0");
}

void TestMainViewPassFilter() {
  Expect(IsMainViewAuthLightingPass(3u, 1u), "main view opaque pass (3, 1) accepted");
  Expect(IsMainViewAuthLightingPass(3u, 2u), "main view sky/translucent pass (3, 2) accepted");
  Expect(!IsMainViewAuthLightingPass(3u, 8u), "main view zero-fog pass (3, 8) rejected");
  Expect(!IsMainViewAuthLightingPass(2u, 1u), "rearview mirror pass (2, 1) rejected");
  Expect(!IsMainViewAuthLightingPass(0u, 1u), "reflection cubemap pass (0, 1) rejected");
  Expect(!IsMainViewAuthLightingPass(1u, 1u), "reflection cubemap pass (1, 1) rejected");
}

void TestStaleTrackGuards() {
  Fm3AuthLightingStore store;
  Fm3ObservedAuthLighting obs{};
  const auto blk = MakeCrownJewelBlock();
  Expect(ExtractFm3AuthLightingFromBlock(blk.data(), blk.size(), nullptr, obs), "seed obs valid");
  obs.track_gen = 5u;
  obs.vdswap_seq = 100u;
  store.Publish(obs);

  Fm3ObservedAuthLighting snap{};
  Expect(store.SnapshotForFrame(5u, 105u, snap), "matching track_gen & fresh seq accepted");
  Expect(!store.SnapshotForFrame(6u, 105u, snap), "mismatched track_gen rejected (stale track)");
  Expect(!store.SnapshotForFrame(5u, 140u, snap), "stale vdswap_seq (>30 frames) rejected");

  store.InvalidateForTrackSwitch(6u);
  Expect(!store.SnapshotForFrame(5u, 105u, snap), "invalidated store rejects old track_gen");
  // Late publish from old track_gen must be dropped after InvalidateForTrackSwitch(6).
  store.Publish(obs);
  Expect(!store.SnapshotForFrame(5u, 105u, snap), "late publish from superseded track_gen dropped");

  obs.track_gen = 6u;
  obs.vdswap_seq = 106u;
  store.Publish(obs);
  Expect(store.SnapshotForFrame(6u, 107u, snap), "fresh publish on new track_gen accepted");
}

// Mandatory negative controls: corrupting c251, c221, c250, or c241 MUST fail loudly.
void TestNegativeControls() {
  const float qnan = std::numeric_limits<float>::quiet_NaN();
  Fm3ObservedAuthLighting obs{};

  // NC1: Corrupt c251 (sunColor) -> NaN, negative, and out-of-range must all fail.
  {
    auto blk = MakeCrownJewelBlock();
    WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkSunColorC251, qnan, 1.0f, 1.0f, 1.0f);
    Expect(!ExtractFm3AuthLightingFromBlock(blk.data(), blk.size(), nullptr, obs) && !obs.state.valid,
           "NC-c251-NaN must fail loudly");

    blk = MakeCrownJewelBlock();
    WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkSunColorC251, -0.5f, 1.0f, 1.0f, 1.0f);
    Expect(!ExtractFm3AuthLightingFromBlock(blk.data(), blk.size(), nullptr, obs) && !obs.state.valid,
           "NC-c251-negative must fail loudly");

    blk = MakeCrownJewelBlock();
    WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkSunColorC251, 250.0f, 1.0f, 1.0f, 1.0f);
    Expect(!ExtractFm3AuthLightingFromBlock(blk.data(), blk.size(), nullptr, obs) && !obs.state.valid,
           "NC-c251-overflow must fail loudly");
  }

  // NC2: Corrupt c221 (LightAmbient) -> NaN, negative, and out-of-range must all fail.
  {
    auto blk = MakeCrownJewelBlock();
    WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkLightAmbientC221, 0.32f, qnan, 0.45f, 1.0f);
    Expect(!ExtractFm3AuthLightingFromBlock(blk.data(), blk.size(), nullptr, obs) && !obs.state.valid,
           "NC-c221-NaN must fail loudly");

    blk = MakeCrownJewelBlock();
    WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkLightAmbientC221, 0.32f, -0.25f, 0.45f, 1.0f);
    Expect(!ExtractFm3AuthLightingFromBlock(blk.data(), blk.size(), nullptr, obs) && !obs.state.valid,
           "NC-c221-negative must fail loudly");

    blk = MakeCrownJewelBlock();
    WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkLightAmbientC221, 150.0f, 0.37f, 0.45f, 1.0f);
    Expect(!ExtractFm3AuthLightingFromBlock(blk.data(), blk.size(), nullptr, obs) && !obs.state.valid,
           "NC-c221-overflow must fail loudly");
  }

  // NC3: Corrupt c250 (sunDir) -> zero vector or non-unit vector must fail.
  {
    auto blk = MakeCrownJewelBlock();
    WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkSunDirC250, 0.0f, 0.0f, 0.0f, 0.0f);
    Expect(!ExtractFm3AuthLightingFromBlock(blk.data(), blk.size(), nullptr, obs),
           "NC-c250-zero must fail loudly");

    blk = MakeCrownJewelBlock();
    WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkSunDirC250, 5.0f, 0.0f, 0.0f, 0.0f);
    Expect(!ExtractFm3AuthLightingFromBlock(blk.data(), blk.size(), nullptr, obs),
           "NC-c250-unnormalized must fail loudly");
  }

  // NC4: Corrupt vc241 (fogMax < 0) must fail.
  {
    auto blk = MakeCrownJewelBlock();
    WriteBeF32x4(blk, Fm3LightingBlockLayout::kBlkFogConstsC241, 80.0f, 0.0001f, 0.0f, -0.1f);
    Expect(!ExtractFm3AuthLightingFromBlock(blk.data(), blk.size(), nullptr, obs),
           "NC-c241-negative-fogmax must fail loudly");
  }

  // NC5: Post-publish corruption of c251 or c221 caught by ValidateFm3AuthLightingForFrame.
  {
    const auto blk = MakeCrownJewelBlock();
    Expect(ExtractFm3AuthLightingFromBlock(blk.data(), blk.size(), nullptr, obs), "baseline valid");
    obs.seq = 1u;
    obs.track_gen = 1u;
    obs.vdswap_seq = 10u;
    Expect(ValidateFm3AuthLightingForFrame(obs, 1u, 11u), "baseline validates");

    auto corrupt_c251 = obs;
    corrupt_c251.state.sun_color[0] = -1.0f;
    Expect(!ValidateFm3AuthLightingForFrame(corrupt_c251, 1u, 11u),
           "NC-post-c251 corruption rejected");

    auto corrupt_c221 = obs;
    corrupt_c221.state.amb_color[1] = 999.0f;
    Expect(!ValidateFm3AuthLightingForFrame(corrupt_c221, 1u, 11u),
           "NC-post-c221 corruption rejected");
  }
}

void TestTrackShL1ExtractionAndNegativeControls() {
  std::unordered_map<uint32_t, uint32_t> mem32;
  auto write_u32 = [&](uint32_t addr, uint32_t val) { mem32[addr] = val; };
  auto write_f32 = [&](uint32_t addr, float val) {
    uint32_t bits = 0u;
    std::memcpy(&bits, &val, sizeof(bits));
    mem32[addr] = bits;
  };
  auto rd_u32 = [&](uint32_t addr, uint32_t& out) -> bool {
    const auto it = mem32.find(addr);
    if (it == mem32.end()) return false;
    out = it->second;
    return true;
  };
  auto rd_f32 = [&](uint32_t addr, float& out) -> bool {
    const auto it = mem32.find(addr);
    if (it == mem32.end()) return false;
    std::memcpy(&out, &it->second, sizeof(out));
    return true;
  };

  constexpr uint32_t kTrack = 0x45000000u;
  constexpr uint32_t kShBase = kTrack + Fm3LightingBlockLayout::kTrackShOfs;
  constexpr uint32_t kEntries = 0x45010000u;
  write_u32(kShBase + Fm3LightingBlockLayout::kShNumProbesOfs, 1u);
  write_u32(kShBase + Fm3LightingBlockLayout::kShNumBandsOfs, 4u);
  write_u32(kShBase + Fm3LightingBlockLayout::kShEntriesVecBeginOfs, kEntries);
  write_u32(kShBase + Fm3LightingBlockLayout::kShEntriesVecEndOfs,
            kEntries + 2u * Fm3LightingBlockLayout::kShEntryStride);

  // Probe 0 at (0,0,0), Probe 1 at (100,0,0)
  write_f32(kEntries + 0u, 0.0f);
  write_f32(kEntries + 4u, 0.0f);
  write_f32(kEntries + 8u, 0.0f);
  for (uint32_t k = 0u; k < 4u; ++k) {
    write_f32(kEntries + 32u + (0u + k) * 4u, 0.1f * float(k + 1u));
    write_f32(kEntries + 32u + (4u + k) * 4u, 0.2f * float(k + 1u));
    write_f32(kEntries + 32u + (8u + k) * 4u, 0.3f * float(k + 1u));
  }
  const uint32_t e1 = kEntries + Fm3LightingBlockLayout::kShEntryStride;
  write_f32(e1 + 0u, 100.0f);
  write_f32(e1 + 4u, 0.0f);
  write_f32(e1 + 8u, 0.0f);
  for (uint32_t k = 0u; k < 4u; ++k) {
    write_f32(e1 + 32u + (0u + k) * 4u, 0.5f + 0.05f * float(k));
    write_f32(e1 + 32u + (4u + k) * 4u, 0.6f + 0.05f * float(k));
    write_f32(e1 + 32u + (8u + k) * 4u, 0.7f + 0.05f * float(k));
  }

  float r[4]{}, g[4]{}, b[4]{};
  const float near_p1[3] = {95.0f, 1.0f, 0.0f};
  Expect(ExtractFm3TrackShL1(kTrack, near_p1, rd_u32, rd_f32, r, g, b),
         "ExtractFm3TrackShL1 succeeds and selects nearest probe 1");
  ExpectNear(r[0], 0.5f, 1e-5f, "SH probe 1 R0");
  ExpectNear(g[2], 0.7f, 1e-5f, "SH probe 1 G2");
  ExpectNear(b[3], 0.85f, 1e-5f, "SH probe 1 B3");

  // Negative Control NC-SH-1: invalid band count (3 != 4) MUST fail loudly!
  write_u32(kShBase + Fm3LightingBlockLayout::kShNumBandsOfs, 3u);
  Expect(!ExtractFm3TrackShL1(kTrack, near_p1, rd_u32, rd_f32, r, g, b),
         "NC-SH-1: unsupported SH band count rejected loudly");

  // Negative Control NC-SH-2: NaN SH coefficient MUST fail loudly!
  write_u32(kShBase + Fm3LightingBlockLayout::kShNumBandsOfs, 4u);
  write_f32(e1 + 32u + 4u, std::numeric_limits<float>::quiet_NaN());
  Expect(!ExtractFm3TrackShL1(kTrack, near_p1, rd_u32, rd_f32, r, g, b),
         "NC-SH-2: NaN SH coefficient rejected loudly");
}

}  // namespace

int main() {
  TestCrownJewelExtraction();
  TestShowroomAndStudioTracks();
  TestMainViewPassFilter();
  TestStaleTrackGuards();
  TestNegativeControls();
  TestTrackShL1ExtractionAndNegativeControls();
  if (g_failures != 0) {
    std::fprintf(stderr, "fm3_auth_lighting_tests: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("fm3_auth_lighting_tests: ALL PASSED\n");
  return 0;
}
