#include "native_audio/fm3_audio_c7.h"

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>

namespace {

using namespace cobalt::native_audio::fm3_audio_c7;

struct FakeGuestMem {
  std::unordered_map<uint32_t, uint8_t> bytes;
  std::vector<uint32_t> write_log;

  void WriteU8(uint32_t addr, uint8_t v) { bytes[addr] = v; }

  void WriteBeU32(uint32_t addr, uint32_t v) {
    bytes[addr + 0u] = static_cast<uint8_t>((v >> 24u) & 0xFFu);
    bytes[addr + 1u] = static_cast<uint8_t>((v >> 16u) & 0xFFu);
    bytes[addr + 2u] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
    bytes[addr + 3u] = static_cast<uint8_t>(v & 0xFFu);
  }

  void WriteBeF32(uint32_t addr, float v) {
    WriteBeU32(addr, std::bit_cast<uint32_t>(v));
  }

  bool ReadU8(uint32_t addr, uint8_t& out) const {
    auto it = bytes.find(addr);
    if (it == bytes.end()) return false;
    out = it->second;
    return true;
  }

  bool ReadU32(uint32_t addr, uint32_t& out) const {
    uint8_t b0 = 0u, b1 = 0u, b2 = 0u, b3 = 0u;
    if (!ReadU8(addr + 0u, b0) || !ReadU8(addr + 1u, b1) ||
        !ReadU8(addr + 2u, b2) || !ReadU8(addr + 3u, b3)) {
      return false;
    }
    out = (uint32_t(b0) << 24u) | (uint32_t(b1) << 16u) | (uint32_t(b2) << 8u) | uint32_t(b3);
    return true;
  }

  bool ReadF32(uint32_t addr, float& out) const {
    uint32_t bits = 0u;
    if (!ReadU32(addr, bits)) return false;
    out = std::bit_cast<float>(bits);
    return true;
  }

  bool TrackedWriteF32(uint32_t addr, float v) {
    write_log.push_back(addr);
    WriteBeF32(addr, v);
    return true;
  }
};

bool Near(float a, float b, float eps = 1e-4f) {
  return std::fabs(a - b) <= eps;
}

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      return false;                                                        \
    }                                                                      \
  } while (0)

// Positive + NC-C7-1: Selective CAudioEngine isolation zeroes ONLY +0x400..+0x42C (12 floats),
// restores them cleanly on disable, NEVER writes protected UI/VO offsets (+996/+1072/+1076/+1080/+1084),
// and rejects corrupted CAudioEngine vtables!
bool TestSelectiveCategoryIsolationAndNC1() {
  FakeGuestMem mem;
  constexpr uint32_t kAe = 0x24000000u;
  mem.WriteBeU32(kAudioEngineSingleton, kAe);
  mem.WriteBeU32(kAe, kAudioEngineVtable);

  // Populate protected UI/VO/MenuSFX floats + 12 driving/music floats.
  mem.WriteBeF32(kAe + kAudioMenuSfxUserOffset, 1.0f);
  mem.WriteBeF32(kAe + kAudioMenuMusicOffset, 0.8f);
  mem.WriteBeF32(kAe + kAudioVoOffset, 0.85f);
  mem.WriteBeF32(kAe + kAudioMenuUiOffset, 0.9f);
  mem.WriteBeF32(kAe + kAudioGameUiOffset, 0.95f);
  for (uint32_t i = 0u; i < kAudioIsolateCategoryCount; ++i) {
    mem.WriteBeF32(kAe + kAudioCategoryTableOffset + i * 4u, 0.75f + 0.01f * float(i));
  }

  auto rd32 = [&](uint32_t a, uint32_t& o) { return mem.ReadU32(a, o); };
  auto rdf = [&](uint32_t a, float& o) { return mem.ReadF32(a, o); };
  auto wrf = [&](uint32_t a, float v) { return mem.TrackedWriteF32(a, v); };

  Fm3GuestCategoryIsolator iso;
  CHECK(iso.Sync(true, kAudioEngineSingleton, rd32, rdf, wrf));
  CHECK(iso.IsIsolated() && iso.IsolatedEngineAddr() == kAe);

  // All 12 driving/music slots (+0x400..+0x42C) MUST be 0.0f.
  for (uint32_t i = 0u; i < kAudioIsolateCategoryCount; ++i) {
    float v = -1.0f;
    CHECK(mem.ReadF32(kAe + kAudioCategoryTableOffset + i * 4u, v) && Near(v, 0.0f));
  }
  // NC-C7-1: Protected UI/VO/MenuSFX offsets MUST remain 100% untouched (never written!).
  for (uint32_t addr : mem.write_log) {
    CHECK(addr != kAe + kAudioMenuSfxUserOffset);
    CHECK(addr != kAe + kAudioMenuMusicOffset);
    CHECK(addr != kAe + kAudioVoOffset);
    CHECK(addr != kAe + kAudioMenuUiOffset);
    CHECK(addr != kAe + kAudioGameUiOffset);
  }
  float chk = 0.0f;
  CHECK(mem.ReadF32(kAe + kAudioMenuSfxUserOffset, chk) && Near(chk, 1.0f));
  CHECK(mem.ReadF32(kAe + kAudioVoOffset, chk) && Near(chk, 0.85f));
  CHECK(mem.ReadF32(kAe + kAudioMenuUiOffset, chk) && Near(chk, 0.9f));
  CHECK(mem.ReadF32(kAe + kAudioGameUiOffset, chk) && Near(chk, 0.95f));

  // Disabling isolation cleanly restores all 12 saved driving floats.
  CHECK(iso.Sync(false, kAudioEngineSingleton, rd32, rdf, wrf));
  CHECK(!iso.IsIsolated());
  for (uint32_t i = 0u; i < kAudioIsolateCategoryCount; ++i) {
    float v = -1.0f;
    CHECK(mem.ReadF32(kAe + kAudioCategoryTableOffset + i * 4u, v));
    CHECK(Near(v, 0.75f + 0.01f * float(i)));
  }

  // NC-C7-1: Wrong CAudioEngine vtable MUST be rejected cleanly with zero writes!
  mem.write_log.clear();
  mem.WriteBeU32(kAe, 0xBAD0C0DEu);
  CHECK(!iso.Sync(true, kAudioEngineSingleton, rd32, rdf, wrf));
  CHECK(!iso.IsIsolated() && mem.write_log.empty());
  return true;
}

// Additive 6ch FMOD mix preserves 100% of guest UI/3-2-1/Rewind/VO across all 6 channels while
// native FMV playback crossfades all 6 guest channels cleanly.
bool TestAdditive6ChMixAndMusicFlagNC2() {
  // Native driving audio (replace_guest_all == false): guest UI/VO stays 100% intact on ch0..5!
  float g_drv[6] = {0.20f, -0.15f, 0.40f, 0.10f, -0.25f, 0.30f};
  MixNativeStereoInto6ChFrame(g_drv, 0.35f, 0.25f, 1.0f, /*replace_guest_all=*/false);
  CHECK(Near(g_drv[0], 0.55f));
  CHECK(Near(g_drv[1], 0.10f));
  CHECK(Near(g_drv[2], 0.40f));
  CHECK(Near(g_drv[3], 0.10f));
  CHECK(Near(g_drv[4], -0.25f));
  CHECK(Near(g_drv[5], 0.30f));

  // Native FMV playback (replace_guest_all == true): guest channels attenuate to 0 at w=1.0!
  float g_fmv[6] = {0.20f, -0.15f, 0.40f, 0.10f, -0.25f, 0.30f};
  MixNativeStereoInto6ChFrame(g_fmv, 0.50f, -0.40f, 1.0f, /*replace_guest_all=*/true);
  CHECK(Near(g_fmv[0], 0.50f) && Near(g_fmv[1], -0.40f));
  CHECK(Near(g_fmv[2], 0.0f) && Near(g_fmv[3], 0.0f) && Near(g_fmv[4], 0.0f) &&
        Near(g_fmv[5], 0.0f));

  // NC-C7-2: cobalt_music == true MUST yield radio_off == false (not inverted!).
  CHECK(!ComputeFm3MusicRadioOff(/*cobalt_music_enabled=*/true));
  CHECK(ComputeFm3MusicRadioOff(/*cobalt_music_enabled=*/false));
  return true;
}

// Positive + NC-C7-4: Wheels[4], drivetrain/FI/damage, other_cars[32] media_name validation,
// and guest-authoritative collision/landing tracker.
bool TestTelemetryOtherCarsCollisionsAndNC4_NC5() {
  FakeGuestMem mem;
  constexpr uint32_t kDyn = 0x32000000u;

  mem.WriteBeU32(kDyn + kDynHasTurbo, 1u);
  mem.WriteBeU32(kDyn + kDynHasSupercharger, 0u);
  mem.WriteBeU32(kDyn + kDynBovFlag, 1u);
  mem.WriteBeF32(kDyn + kDynManifoldAbsPsi, 28.7f);  // 28.7 - 14.7 = 14.0 PSI boost
  mem.WriteBeF32(kDyn + kDynTurboNormRpm, 0.82f);
  mem.WriteBeF32(kDyn + kDynControlsClutch, 0.30f);
  mem.WriteBeF32(kDyn + kDynEngineDamage, 0.15f);
  mem.WriteBeF32(kDyn + kDynTransDamage, 0.05f);

  // Guest wheel order FL=0, FR=1, RL=2, RR=3 -> Shift order FL=0, FR=1, RR=2, RL=3.
  for (uint32_t gw = 0u; gw < 4u; ++gw) {
    const uint32_t wa = kDyn + kDynWheelsBase + gw * kDynWheelStride;
    mem.WriteBeF32(wa + kWheelSuspVel, 0.5f + 0.1f * float(gw));
    mem.WriteBeF32(wa + kWheelOmegaRads, 50.0f + 5.0f * float(gw));
    mem.WriteU8(wa + kWheelSurfaceTypeId, static_cast<uint8_t>(gw + 2u));
    mem.WriteBeF32(wa + kWheelSlipRatio, 0.12f);
    mem.WriteBeF32(wa + kWheelSlipAngle, 0.08f);
    mem.WriteBeF32(wa + kWheelLoadFzA, 2500.0f);
    mem.WriteBeF32(wa + kWheelLoadFzB, 1000.0f);
    mem.WriteBeF32(wa + kWheelBottomOutExcess, (gw == 3u) ? 0.04f : 0.0f);
    mem.WriteU8(wa + kWheelContact, 1u);
  }

  auto rd32 = [&](uint32_t a, uint32_t& o) { return mem.ReadU32(a, o); };
  auto rd8 = [&](uint32_t a, uint8_t& o) { return mem.ReadU8(a, o); };
  auto rdf = [&](uint32_t a, float& o) { return mem.ReadF32(a, o); };

  Fm3DrivetrainAudioState dt{};
  CHECK(ReadFm3PlayerDrivetrainAudio(kDyn, rd32, rdf, dt));
  CHECK(dt.valid && dt.has_turbo && !dt.has_supercharger && dt.bov_open);
  CHECK(Near(dt.turbo_psi, 14.0f, 1e-2f) && Near(dt.turbo_norm_rpm, 0.82f));
  CHECK(Near(dt.clutch_pos, 0.30f) && Near(dt.engine_damage, 0.15f) &&
        Near(dt.drivetrain_damage, 0.05f));

  ShiftAudioWheelState wheels[4]{};
  CHECK(ReadFm3WheelAudioState(kDyn, rd8, rdf, wheels));
  // Shift slot 2 is guest RR (gw=3): surface_index=5, bottom_out_force=0.04.
  CHECK(wheels[2].contact == 1u && wheels[2].surface_index == 5u);
  CHECK(Near(wheels[2].load, 3500.0f, 1e-1f) && Near(wheels[2].bottom_out_force, 0.04f));
  CHECK(Near(wheels[0].wheel_rpm, 50.0f * kRadsToRpm, 1e-1f));

  // OtherCar positive + NC-C7-4 negative control (missing media_name rejected!).
  const double pos[3] = {10.0, 1.0, -20.0};
  const float vel[3] = {0.0f, 0.0f, 30.0f};
  ShiftAudioOtherCar oc{};
  CHECK(BuildFm3OtherCarAudio("AUD_R8_08", pos, vel, 5400.0f, 900.0f, 8250.0f, 30.0f, 0.9f, 0.1f,
                              oc));
  CHECK(std::strcmp(oc.media_name, "AUD_R8_08") == 0);
  CHECK(Near(oc.idle_rpm, 900.0f) && Near(oc.redline_rpm, 8250.0f));
  CHECK(Near(oc.speed_mph, 30.0f * kMpsToMph, 1e-2f));
  // NC-C7-4: empty media_name MUST fail cleanly!
  CHECK(!BuildFm3OtherCarAudio("", pos, vel, 5400.0f, 900.0f, 8250.0f, 30.0f, 0.9f, 0.1f, oc));

  // Real guest collision & landing tracker (no velocity decel heuristic!).
  Fm3GuestCollisionTracker trk;
  auto ev0 = trk.Step(1u, 0u, 0.0f, 0u, 30.0f, wheels);
  CHECK(!ev0.collision && !ev0.landing);
  auto ev_smash = trk.Step(1u, 1u, 0.0f, 0u, 28.0f, wheels);
  CHECK(ev_smash.collision && !ev_smash.is_vehicle_hit && ev_smash.rel_speed_mps > 2.0f);
  auto ev_car_hit = trk.Step(1u, 1u, 0.08f, 0u, 20.0f, wheels);
  CHECK(ev_car_hit.collision && ev_car_hit.is_vehicle_hit);

  // Airborne -> grounded landing event.
  ShiftAudioWheelState air_w[4]{};
  (void)trk.Step(1u, 1u, 0.08f, 0u, 20.0f, air_w);
  auto ev_land = trk.Step(1u, 1u, 0.08f, 0u, 20.0f, wheels);
  CHECK(ev_land.landing && ev_land.landing_speed_mps >= 1.0f);

  // NC-C7-5: Offscreen thumbnail/showroom helper tracks MUST be rejected by ShouldSwitchFm3AudioWorld!
  CHECK(ShouldSwitchFm3AudioWorld("CrownJewel", "ribbon_04"));
  CHECK(ShouldSwitchFm3AudioWorld("FujimiKaido", "ribbon_00"));
  CHECK(!ShouldSwitchFm3AudioWorld("UIThumbnail", "ribbon_00"));
  CHECK(!ShouldSwitchFm3AudioWorld("UIThumbig", "ribbon_00"));
  CHECK(!ShouldSwitchFm3AudioWorld("UILivery", "ribbon_00"));
  CHECK(!ShouldSwitchFm3AudioWorld("UITrack", "ribbon_00"));
  CHECK(!ShouldSwitchFm3AudioWorld("", "ribbon_00"));
  return true;
}

// Positive + NC-C7-6..10: Guest VO ducking bridge (CAudioEngine+1432/+1428, CMusic+948,
// sustained isolated VO PCM detector, pre-event 3-2-1 ambience guard) and WAV/LUFS sanity checks.
bool TestVoDuckingAndAudioSanityNC6_NC10() {
  FakeGuestMem mem;
  constexpr uint32_t kAe = 0x24000000u;
  constexpr uint32_t kDefMgr = 0x24100000u;
  constexpr uint32_t kMgr = 0x24200000u;
  constexpr uint32_t kMusic = 0x24300000u;

  mem.WriteBeU32(kAudioEngineSingleton, kAe);
  mem.WriteBeU32(kAe, kAudioEngineVtable);
  mem.WriteBeF32(kAe + kAudioEngineDuckFadeCurrOffset, 1.0f);
  mem.WriteBeF32(kAe + kAudioEngineDuckFadeTargetOffset, 1.0f);

  mem.WriteBeU32(kAudioManagerDeferredSingleton, kDefMgr);
  mem.WriteBeU32(kDefMgr + kAudioManagerDeferredMgrOffset, kMgr);
  mem.WriteBeU32(kMgr, kAudioManagerVtable);
  mem.WriteBeU32(kMgr + kAudioManagerMusicPtrOffset, kMusic);
  mem.WriteBeU32(kMusic, kMusicVtable);
  mem.WriteBeF32(kMusic + kMusicDuckGainOffset, 1.0f);

  auto rd32 = [&](uint32_t a, uint32_t& o) { return mem.ReadU32(a, o); };
  auto rdf = [&](uint32_t a, float& o) { return mem.ReadF32(a, o); };

  // NC-C7-6: Normal driving (ae=1.0, music=1.0, silent isolated VO) MUST NOT falsely duck!
  auto st0 = ReadFm3GuestVoDuckingState(/*isolated_vo=*/false, /*pre_event=*/false,
                                        /*paused=*/false, /*rewinding=*/false, rd32, rdf);
  CHECK(st0.ae_valid && st0.music_valid && !st0.vo_ducking);

  // Positive: CAudioEngine+1432 drops to 0.35f -> guest_engine_ducking & vo_ducking MUST assert!
  mem.WriteBeF32(kAe + kAudioEngineDuckFadeCurrOffset, 0.35f);
  auto st1 = ReadFm3GuestVoDuckingState(false, false, false, false, rd32, rdf);
  CHECK(st1.guest_engine_ducking && !st1.guest_music_ducking && st1.vo_ducking);

  // Restore CAudioEngine, drop CMusic+948 to 0.25f -> guest_music_ducking & vo_ducking MUST assert!
  mem.WriteBeF32(kAe + kAudioEngineDuckFadeCurrOffset, 1.0f);
  mem.WriteBeF32(kMusic + kMusicDuckGainOffset, 0.25f);
  auto st2 = ReadFm3GuestVoDuckingState(false, false, false, false, rd32, rdf);
  CHECK(!st2.guest_engine_ducking && st2.guest_music_ducking && st2.vo_ducking);

  // Restore CMusic -> ducking releases cleanly!
  mem.WriteBeF32(kMusic + kMusicDuckGainOffset, 1.0f);
  auto st3 = ReadFm3GuestVoDuckingState(false, false, false, false, rd32, rdf);
  CHECK(!st3.vo_ducking);

  // NC-C7-7: Isolated VO speech energy asserts during pure driving, but MUST NOT falsely assert
  // during pre-event 3-2-1 ambience (pre_event=true), pause, or rewind!
  auto st_vo_drv = ReadFm3GuestVoDuckingState(true, false, false, false, rd32, rdf);
  CHECK(st_vo_drv.isolated_vo_speech && st_vo_drv.vo_ducking);
  auto st_vo_pre = ReadFm3GuestVoDuckingState(true, true, false, false, rd32, rdf);
  CHECK(!st_vo_pre.isolated_vo_speech && !st_vo_pre.vo_ducking);
  auto st_vo_pause = ReadFm3GuestVoDuckingState(true, false, true, false, rd32, rdf);
  CHECK(!st_vo_pause.isolated_vo_speech && !st_vo_pause.vo_ducking);

  // NC-C7-8: Corrupted CAudioEngine / CMusic vtables MUST be rejected cleanly!
  mem.WriteBeU32(kAe, 0xBAD0C0DEu);
  mem.WriteBeF32(kAe + kAudioEngineDuckFadeCurrOffset, 0.10f);
  mem.WriteBeU32(kMusic, 0xDEAD1234u);
  mem.WriteBeF32(kMusic + kMusicDuckGainOffset, 0.10f);
  auto st_bad = ReadFm3GuestVoDuckingState(false, false, false, false, rd32, rdf);
  CHECK(!st_bad.ae_valid && !st_bad.music_valid && !st_bad.vo_ducking);

  // NC-C7-9: Isolated VO PCM energy tracker rejects short UI clicks (10 blocks = 53ms),
  // asserts on sustained VO speech (>= 48 blocks = 256ms), and releases cleanly after silence!
  Fm3IsolatedVoEnergyTracker vo_trk;
  std::vector<float> click_blk(256u * 6u, 0.15f);
  std::vector<float> silent_blk(256u * 6u, 0.0f);
  for (int i = 0; i < 10; ++i) {
    CHECK(!vo_trk.ObservePreMix6ChBlock(click_blk.data(), 256u, true));
  }
  CHECK(!vo_trk.ObservePreMix6ChBlock(silent_blk.data(), 256u, true));
  for (uint32_t i = 0u; i < Fm3IsolatedVoEnergyTracker::kAttackBlocks - 1u; ++i) {
    CHECK(!vo_trk.ObservePreMix6ChBlock(click_blk.data(), 256u, true));
  }
  CHECK(vo_trk.ObservePreMix6ChBlock(click_blk.data(), 256u, true));
  for (uint32_t i = 0u; i < Fm3IsolatedVoEnergyTracker::kReleaseBlocks; ++i) {
    (void)vo_trk.ObservePreMix6ChBlock(silent_blk.data(), 256u, true);
  }
  CHECK(!vo_trk.IsActive());

  // NC-C7-10: Audio sanity accumulator passes normal driving PCM and catches silence + clipping!
  Fm3AudioSanityAccumulator acc_ok;
  std::vector<float> good_lr(256u * 2u, 0.0f);
  for (size_t i = 0; i < 256u; ++i) {
    const float s = 0.20f * std::sin(float(i) * 0.15f);
    good_lr[i * 2u] = s;
    good_lr[i * 2u + 1u] = s;
  }
  for (int b = 0; b < 30; ++b) acc_ok.ObserveStereoBlock(good_lr.data(), 256u, true, false);
  const auto sum_ok = acc_ok.Summarize();
  CHECK(sum_ok.sane && sum_ok.rms_dbfs > -25.0f && sum_ok.rms_dbfs < -10.0f &&
        sum_ok.clipped_samples == 0u && sum_ok.approx_lufs > -25.0f);

  Fm3AudioSanityAccumulator acc_silent;
  std::vector<float> zero_lr(256u * 2u, 0.0f);
  for (int b = 0; b < 30; ++b) acc_silent.ObserveStereoBlock(zero_lr.data(), 256u, true, false);
  CHECK(!acc_silent.Summarize().sane);

  Fm3AudioSanityAccumulator acc_clip;
  std::vector<float> clip_lr(256u * 2u, 1.0f);
  for (int b = 0; b < 30; ++b) acc_clip.ObserveStereoBlock(clip_lr.data(), 256u, true, false);
  CHECK(!acc_clip.Summarize().sane && acc_clip.Summarize().clipped_ratio > 0.99f);
  return true;
}

// NC-C7-3: Prove DetectPhysicsImpulses heuristic is completely retired from forzatech_audio_bridge.cpp!
bool TestNC3_DetectPhysicsImpulsesRetired() {
#if defined(COBALT_AUDIO_BRIDGE_CPP_PATH)
  std::ifstream ifs(COBALT_AUDIO_BRIDGE_CPP_PATH);
  CHECK(ifs.is_open());
  std::ostringstream ss;
  ss << ifs.rdbuf();
  const std::string src = ss.str();
  CHECK(src.find("DetectPhysicsImpulses") == std::string::npos);
  CHECK(src.find("ComputeFm3MusicRadioOff") != std::string::npos);
  CHECK(src.find("Fm3GuestCategoryIsolator") != std::string::npos);
  CHECK(src.find("SetGuestVoPassthroughActive") != std::string::npos);
#endif
  return true;
}

}  // namespace

int main() {
  if (!TestSelectiveCategoryIsolationAndNC1()) return 1;
  if (!TestAdditive6ChMixAndMusicFlagNC2()) return 2;
  if (!TestTelemetryOtherCarsCollisionsAndNC4_NC5()) return 3;
  if (!TestVoDuckingAndAudioSanityNC6_NC10()) return 4;
  if (!TestNC3_DetectPhysicsImpulsesRetired()) return 5;
  std::printf("fm3_audio_c7_tests: PASS (5/5 incl. NC-C7-1..10)\n");
  return 0;
}
