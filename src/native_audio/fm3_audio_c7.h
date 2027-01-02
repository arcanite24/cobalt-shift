#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

#include <shift/forzatech_audio_api.h>

namespace cobalt::native_audio::fm3_audio_c7 {

// Verified FM3 Ultimate Collection (v0.0.0.8, 4D53084D) Slice C7 audio constants.
// Traced directly from sub_827EC840 (CAudioEngine::LoadConfigXml), sub_827F4090
// (UI/3-2-1 emitter volume), sub_828BA130 (Rewind SFX volume), sub_821E5FA8
// (FMOD Ex XAudio1 6ch submitter), and ICarDynamics / CWheel offsets in
// config/mod/fm3-symbols.toml.
inline constexpr uint32_t kAudioEngineSingleton = 0x82C78CDCu;  // *(u32*) = CAudioEngine*
inline constexpr uint32_t kAudioEngineVtable = 0x820FC804u;     // CAudioEngine vtable
inline constexpr uint32_t kAudioUserMixerOffset = 992u;         // 0x3E0 float[8]
inline constexpr uint32_t kAudioMenuSfxUserOffset = 996u;       // 0x3E4 MenuSoundFX (PROTECTED!)
inline constexpr uint32_t kAudioCategoryTableOffset = 1024u;    // 0x400 float[12] driving/music
inline constexpr uint32_t kAudioIsolateCategoryCount = 12u;     // +1024..+1068 (0x400..0x42C)
inline constexpr uint32_t kAudioMenuMusicOffset = 1072u;        // 0x430 menu_music (PROTECTED!)
inline constexpr uint32_t kAudioVoOffset = 1076u;               // 0x434 VO / narrator (PROTECTED!)
inline constexpr uint32_t kAudioMenuUiOffset = 1080u;           // 0x438 menu_ui (PROTECTED!)
inline constexpr uint32_t kAudioGameUiOffset = 1084u;           // 0x43C game_ui (PROTECTED!)

// Verified FM3 UC v0.0.0.8 guest VO / ducking addresses & offsets:
// - CAudioEngine (+1424 start, +1428 target, +1432 current, +1436 duration, +1441 in_game):
//   init to 1.0f in sub_827EDA80, lerped in sub_827E7370 (called by CAudioEngine::Update
//   sub_827E9500), written by sub_827E8A00/sub_827E8A08, and multiplied into all 5 driving/car
//   user mixer getters (sub_827E7B10/B20/B30/B40/B70) while NEVER ducking +996 MenuSoundFX/UI/VO.
// - CAudioManagerDeferred (*(0x82C21AB0) -> +12 CAudioManager* vtbl 0x8200533C -> +8 CMusic* vtbl
//   0x820FD10C -> +948 f32 music_duck_gain): init 1.0f in sub_827EEA98, written by sub_827EE538,
//   applied to in-race music layers 1 & 2 in CMusic::Update sub_827F0250.
inline constexpr uint32_t kAudioManagerDeferredSingleton = 0x82C21AB0u;
inline constexpr uint32_t kAudioManagerDeferredMgrOffset = 12u;
inline constexpr uint32_t kAudioManagerVtable = 0x8200533Cu;
inline constexpr uint32_t kAudioManagerMusicPtrOffset = 8u;
inline constexpr uint32_t kMusicVtable = 0x820FD10Cu;
inline constexpr uint32_t kMusicActivePlaylistOffset = 8u;          // u32 [0..3]
inline constexpr uint32_t kMusicPlaylistsVecOffset = 12u;           // 4 x 24B vector<SongEntry>
inline constexpr uint32_t kMusicActiveSoundsOffset = 108u;          // 4 x ISound*
inline constexpr uint32_t kMusicActiveSongsOffset = 124u;           // 4 x 180B SongEntry
inline constexpr uint32_t kMusicSongStride = 180u;
inline constexpr uint32_t kMusicSongIntroFilenameOffset = 112u;     // 28B BE MSVC std::string (sub_827F0110)
inline constexpr uint32_t kMusicSongFilenameOffset = 144u;          // 28B BE MSVC std::string
inline constexpr uint32_t kMusicIntroSoundOffset = 844u;            // ISound* active intro handle (sub_827F0110)
inline constexpr uint32_t kMusicMainSoundOffset = 848u;             // ISound* active main handle
inline constexpr uint32_t kMusicMaxLayers = 4u;
inline constexpr uint32_t kMsvcStringSsoCap = 16u;
inline constexpr uint32_t kMusicDuckGainOffset = 948u;              // 0x3B4 f32
inline constexpr uint32_t kAudioEngineDuckFadeStartOffset = 1424u;  // 0x590 f32
inline constexpr uint32_t kAudioEngineDuckFadeTargetOffset = 1428u; // 0x594 f32
inline constexpr uint32_t kAudioEngineDuckFadeCurrOffset = 1432u;   // 0x598 f32
inline constexpr uint32_t kAudioEngineDuckFadeDurOffset = 1436u;    // 0x59C f32
inline constexpr uint32_t kAudioEngineSfxSliderFlagOffset = 1440u;  // 0x5A0 u8 (sub_827E7B40)
inline constexpr uint32_t kAudioEngineIsInGameOffset = 1441u;       // 0x5A1 u8
inline constexpr float kVoDuckGainThreshold = 0.95f;

// Verified ICarDynamics & CWheel audio telemetry offsets (config/mod/fm3-symbols.toml):
inline constexpr uint32_t kDynEngineOmegaRads = 324u;     // f32 rad/s
inline constexpr uint32_t kDynEngineDamage = 332u;        // f32 [0..1]
inline constexpr uint32_t kDynTurboNormRpm = 360u;        // f32
inline constexpr uint32_t kDynManifoldAbsPsi = 364u;      // f32 (boost = val - 14.7)
inline constexpr uint32_t kDynBovFlag = 368u;             // u32
inline constexpr uint32_t kDynEngineTorqueNorm = 396u;    // f32 [-1..1] (sub_821EC738 / sub_821FA888)
inline constexpr uint32_t kDynRedlineRads = 452u;         // f32
inline constexpr uint32_t kDynIdleRads = 1680u;           // f32
inline constexpr uint32_t kDynHasTurbo = 1856u;           // u32
inline constexpr uint32_t kDynHasSupercharger = 1860u;    // u32
inline constexpr uint32_t kDynSpeedMps = 2792u;           // f32
inline constexpr uint32_t kDynTransDamage = 3036u;        // f32 [0..1]
inline constexpr uint32_t kDynControlsGas = 3408u;        // f32
inline constexpr uint32_t kDynControlsClutch = 3420u;     // f32 (SCarControls + 12)
inline constexpr uint32_t kDynWheelsBase = 3440u;         // 4 * 1040B
inline constexpr uint32_t kDynWheelStride = 1040u;
inline constexpr uint32_t kWheelSuspVel = 4u;             // f32
inline constexpr uint32_t kWheelOmegaRads = 12u;          // f32
inline constexpr uint32_t kWheelSurfaceTypeId = 305u;     // u8 (valid iff contact != 0)
inline constexpr uint32_t kWheelSlipRatio = 512u;         // f32
inline constexpr uint32_t kWheelSlipAngle = 536u;         // f32
inline constexpr uint32_t kWheelLoadFzA = 692u;           // f32
inline constexpr uint32_t kWheelLoadFzB = 716u;           // f32
inline constexpr uint32_t kWheelBottomOutExcess = 740u;   // f32
inline constexpr uint32_t kWheelContact = 812u;           // u8

inline constexpr float kRadsToRpm = 9.5492966f;
inline constexpr float kMpsToMph = 2.2369363f;
inline constexpr float kAtmPsi = 14.7f;

inline bool IsPlausibleGuestPtr(uint32_t ptr) {
  return ptr >= 0x00010000u && ptr < 0xE0000000u;
}

// Fixes the inverted cobalt_music bug:
//   cobalt_music == true  -> radio_off == false (music ENABLED)
//   cobalt_music == false -> radio_off == true  (music MUTED)
inline bool ComputeFm3MusicRadioOff(bool cobalt_music_enabled) {
  return !cobalt_music_enabled;
}

// Rejects empty track names and offscreen UI thumbnail/showroom helper worlds so
// shift_audio_set_world() never switches track ambience to a thumbnail studio.
inline bool ShouldSwitchFm3AudioWorld(std::string_view track, std::string_view /*ribbon*/) {
  if (track.empty()) return false;
  std::string lower;
  lower.reserve(track.size());
  for (char c : track) {
    lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  if (lower == "uitrack" || lower == "uiwhite" || lower == "uilivery" || lower == "uiupgrades" ||
      lower == "uithumbnail" || lower == "uithumbig" || lower.rfind("uithumb", 0) == 0) {
    return false;
  }
  return true;
}

// Mixes stereo native audio into a 6-channel guest FMOD frame (FL, FR, C, LFE, SL, SR).
//   replace_guest_all == true  (ONLY for native FMV playback!): crossfades all 6 guest channels
//                              down by (1 - weight) and outputs FMV stereo on FL/FR.
//   replace_guest_all == false (native driving audio!): ADDITIVE mix onto FL/FR while keeping
//                              100% of guest FL/FR/C/LFE/SL/SR intact so guest UI4 clicks,
//                              3-2-1 countdown, Rewind SFX, and VO remain at 100% volume while
//                              driving categories (+0x400..+0x42C) are selectively zeroed.
inline void MixNativeStereoInto6ChFrame(float g[6], float nat_l, float nat_r, float weight,
                                        bool replace_guest_all) {
  const float w = std::clamp(weight, 0.0f, 1.0f);
  if (w <= 0.0f) return;
  if (replace_guest_all) {
    const float keep = 1.0f - w;
    g[0] = std::clamp(g[0] * keep + nat_l * w, -1.0f, 1.0f);
    g[1] = std::clamp(g[1] * keep + nat_r * w, -1.0f, 1.0f);
    for (int ch = 2; ch < 6; ++ch) {
      g[ch] = std::clamp(g[ch] * keep, -1.0f, 1.0f);
    }
  } else {
    g[0] = std::clamp(g[0] + nat_l * w, -1.0f, 1.0f);
    g[1] = std::clamp(g[1] + nat_r * w, -1.0f, 1.0f);
  }
}

// Selectively zeroes ONLY the 12 verified driving/race/in-race-music category floats at
// *(0x82C78CDC) + 0x400..0x42C (CAudioEngine, verified vtable 0x820FC804), saving their original
// values and restoring them cleanly when native driving audio disables or switches to retail FMOD.
// Protected offsets (+996 MenuSoundFX, +1072 menu_music, +1076 VO, +1080 menu_ui, +1084 game_ui)
// are NEVER written.
class Fm3GuestCategoryIsolator {
 public:
  bool IsIsolated() const { return isolated_; }
  uint32_t IsolatedEngineAddr() const { return engine_addr_; }
  const std::array<float, kAudioIsolateCategoryCount>& SavedCategories() const { return saved_; }

  template <typename ReadU32Fn, typename ReadF32Fn, typename WriteF32Fn>
  bool Sync(bool want_isolate, uint32_t singleton_global_addr, ReadU32Fn&& read_u32,
            ReadF32Fn&& read_f32, WriteF32Fn&& write_f32) {
    if (!IsPlausibleGuestPtr(singleton_global_addr)) return false;
    uint32_t ae = 0u, vtbl = 0u;
    if (!read_u32(singleton_global_addr, ae) || !IsPlausibleGuestPtr(ae)) {
      if (!want_isolate) Reset();
      return false;
    }
    if (!read_u32(ae, vtbl) || vtbl != kAudioEngineVtable) {
      if (!want_isolate) Reset();
      return false;
    }

    if (want_isolate) {
      if (!isolated_ || engine_addr_ != ae) {
        std::array<float, kAudioIsolateCategoryCount> snap{};
        for (uint32_t i = 0u; i < kAudioIsolateCategoryCount; ++i) {
          float v = 0.0f;
          if (!read_f32(ae + kAudioCategoryTableOffset + i * 4u, v) || !std::isfinite(v)) {
            return false;
          }
          snap[i] = std::clamp(v, 0.0f, 2.0f);
        }
        saved_ = snap;
        engine_addr_ = ae;
        isolated_ = true;
      } else {
        // If guest reloaded AudioEngineConfig.xml and raised any slot back above 0, preserve
        // the fresh retail value before re-zeroing it.
        for (uint32_t i = 0u; i < kAudioIsolateCategoryCount; ++i) {
          float cur = 0.0f;
          if (read_f32(ae + kAudioCategoryTableOffset + i * 4u, cur) && std::isfinite(cur) &&
              cur > 1e-4f) {
            saved_[i] = std::clamp(cur, 0.0f, 2.0f);
          }
        }
      }
      for (uint32_t i = 0u; i < kAudioIsolateCategoryCount; ++i) {
        if (!write_f32(ae + kAudioCategoryTableOffset + i * 4u, 0.0f)) return false;
      }
      return true;
    }

    if (isolated_) {
      if (engine_addr_ == ae) {
        for (uint32_t i = 0u; i < kAudioIsolateCategoryCount; ++i) {
          (void)write_f32(ae + kAudioCategoryTableOffset + i * 4u, saved_[i]);
        }
      }
      Reset();
    }
    return true;
  }

  void Reset() {
    isolated_ = false;
    engine_addr_ = 0u;
    saved_.fill(0.0f);
  }

 private:
  bool isolated_ = false;
  uint32_t engine_addr_ = 0u;
  std::array<float, kAudioIsolateCategoryCount> saved_{};
};

struct Fm3DrivetrainAudioState {
  bool valid = false;
  bool has_turbo = false;
  bool has_supercharger = false;
  bool bov_open = false;
  float turbo_psi = 0.0f;
  float turbo_norm_rpm = 0.0f;
  float clutch_pos = 0.0f;
  float engine_damage = 0.0f;
  float drivetrain_damage = 0.0f;
  float engine_torque = 0.0f;  // Verified ICarDynamics+396 [-1..1] (PosTorque/NegTorque)
};

template <typename ReadU32Fn, typename ReadF32Fn>
inline bool ReadFm3PlayerDrivetrainAudio(uint32_t dyn_addr, ReadU32Fn&& read_u32,
                                         ReadF32Fn&& read_f32, Fm3DrivetrainAudioState& out) {
  out = {};
  if (!IsPlausibleGuestPtr(dyn_addr)) return false;

  uint32_t has_t = 0u, has_sc = 0u, bov = 0u;
  float man_psi = kAtmPsi, t_rpm = 0.0f, clutch = 0.0f, eng_dmg = 0.0f, tr_dmg = 0.0f;
  float eng_torque = 0.0f;
  if (!read_u32(dyn_addr + kDynHasTurbo, has_t) ||
      !read_u32(dyn_addr + kDynHasSupercharger, has_sc) ||
      !read_u32(dyn_addr + kDynBovFlag, bov) ||
      !read_f32(dyn_addr + kDynManifoldAbsPsi, man_psi) ||
      !read_f32(dyn_addr + kDynTurboNormRpm, t_rpm) ||
      !read_f32(dyn_addr + kDynControlsClutch, clutch) ||
      !read_f32(dyn_addr + kDynEngineDamage, eng_dmg) ||
      !read_f32(dyn_addr + kDynTransDamage, tr_dmg)) {
    return false;
  }
  if (!read_f32(dyn_addr + kDynEngineTorqueNorm, eng_torque) || !std::isfinite(eng_torque)) {
    eng_torque = 0.0f;
  }

  out.valid = true;
  out.has_turbo = (has_t != 0u);
  out.has_supercharger = (has_sc != 0u);
  out.bov_open = (bov != 0u);
  out.turbo_psi = std::isfinite(man_psi) ? std::max(0.0f, man_psi - kAtmPsi) : 0.0f;
  out.turbo_norm_rpm = std::isfinite(t_rpm) ? std::clamp(t_rpm, 0.0f, 2.0f) : 0.0f;
  out.clutch_pos = std::isfinite(clutch) ? std::clamp(clutch, 0.0f, 1.0f) : 0.0f;
  out.engine_damage = std::isfinite(eng_dmg) ? std::clamp(eng_dmg, 0.0f, 1.0f) : 0.0f;
  out.drivetrain_damage = std::isfinite(tr_dmg) ? std::clamp(tr_dmg, 0.0f, 1.0f) : 0.0f;
  out.engine_torque = std::clamp(eng_torque, -1.0f, 1.0f);
  return true;
}

// Reads FM3's 4 CWheel blocks (FL=0, FR=1, RL=2, RR=3) into ShiftAudioWheel[4]
// (Shift order: FL=0, FR=1, RR=2, RL=3).
template <typename ReadU8Fn, typename ReadF32Fn>
inline bool ReadFm3WheelAudioState(uint32_t dyn_addr, ReadU8Fn&& read_u8, ReadF32Fn&& read_f32,
                                   ShiftAudioWheelState out_wheels[4]) {
  for (int i = 0; i < 4; ++i) out_wheels[i] = {};
  if (!IsPlausibleGuestPtr(dyn_addr)) return false;

  constexpr uint32_t kGuestWheelForShift[4] = {0u, 1u, 3u, 2u};
  for (int sw = 0; sw < 4; ++sw) {
    const uint32_t wa = dyn_addr + kDynWheelsBase + kGuestWheelForShift[sw] * kDynWheelStride;
    float susp_v = 0.0f, omega = 0.0f, slip_r = 0.0f, slip_a = 0.0f;
    float fz_a = 0.0f, fz_b = 0.0f, bottom_out = 0.0f;
    uint8_t surf = 0u, contact = 0u;
    if (!read_f32(wa + kWheelSuspVel, susp_v) ||
        !read_f32(wa + kWheelOmegaRads, omega) ||
        !read_u8(wa + kWheelSurfaceTypeId, surf) ||
        !read_f32(wa + kWheelSlipRatio, slip_r) ||
        !read_f32(wa + kWheelSlipAngle, slip_a) ||
        !read_f32(wa + kWheelLoadFzA, fz_a) ||
        !read_f32(wa + kWheelLoadFzB, fz_b) ||
        !read_f32(wa + kWheelBottomOutExcess, bottom_out) ||
        !read_u8(wa + kWheelContact, contact)) {
      return false;
    }
    auto& dst = out_wheels[sw];
    dst.slip_ratio = (std::isfinite(slip_r) && std::fabs(slip_r) < 10.0f) ? slip_r : 0.0f;
    dst.slip_angle = (std::isfinite(slip_a) && std::fabs(slip_a) < 10.0f) ? slip_a : 0.0f;
    dst.wheel_rpm = (std::isfinite(omega) && std::fabs(omega) < 600.0f)
                        ? std::fabs(omega * kRadsToRpm)
                        : 0.0f;
    const float load_sum =
        (std::isfinite(fz_a) ? fz_a : 0.0f) + (std::isfinite(fz_b) ? fz_b : 0.0f);
    dst.load = std::max(0.0f, load_sum);
    dst.bottom_out_force = std::isfinite(bottom_out) ? std::max(0.0f, bottom_out) : 0.0f;
    dst.susp_vel = (std::isfinite(susp_v) && std::fabs(susp_v) < 100.0f) ? susp_v : 0.0f;
    dst.contact = contact ? 1u : 0u;
    dst.surface_index = contact ? surf : 0u;
  }
  return true;
}

// Populates an ABI v7 ShiftAudioOtherCar from a non-player FM3 car.
// Rejects cars with missing media_name or non-finite positions (Zero Silent Fallbacks).
inline bool BuildFm3OtherCarAudio(const char* media_name, const double pos[3], const float vel[3],
                                  float rpm, float idle_rpm, float redline_rpm, float speed_mps,
                                  float throttle, float max_wheel_slip,
                                  ShiftAudioOtherCar& out) {
  out = {};
  if (!media_name || !media_name[0]) return false;
  if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2])) return false;

  std::snprintf(out.media_name, sizeof(out.media_name), "%s", media_name);
  out.position[0] = float(pos[0]);
  out.position[1] = float(pos[1]);
  out.position[2] = float(pos[2]);
  out.velocity[0] = std::isfinite(vel[0]) ? vel[0] : 0.0f;
  out.velocity[1] = std::isfinite(vel[1]) ? vel[1] : 0.0f;
  out.velocity[2] = std::isfinite(vel[2]) ? vel[2] : 0.0f;
  out.rpm = (std::isfinite(rpm) && rpm > 0.0f) ? rpm : 900.0f;
  out.idle_rpm = (std::isfinite(idle_rpm) && idle_rpm > 100.0f) ? idle_rpm : 900.0f;
  out.redline_rpm = (std::isfinite(redline_rpm) && redline_rpm > 1500.0f) ? redline_rpm : 7500.0f;
  out.speed_mph = std::isfinite(speed_mps) ? std::fabs(speed_mps) * kMpsToMph : 0.0f;
  out.throttle = std::isfinite(throttle) ? std::clamp(throttle, 0.0f, 1.0f) : 0.0f;
  out.slip = std::isfinite(max_wheel_slip) ? std::clamp(max_wheel_slip, 0.0f, 2.0f) : 0.0f;
  return true;
}

// Guest-authoritative collision & landing event detector driven strictly by real FM3 state
// transitions (CWorldCollObjMan disturbed count from OnCollision 0x822D3328, CCarSubModel
// damage/detached_mask deltas, and CWheel contact/bottom_out_force transitions) — retires the
// fake velocity-deceleration DetectPhysicsImpulses heuristic completely.
struct Fm3GuestCollisionEvents {
  bool collision = false;
  bool is_vehicle_hit = false;
  float rel_speed_mps = 0.0f;
  uint8_t surface_index = 0u;

  bool landing = false;
  float landing_speed_mps = 0.0f;
};

class Fm3GuestCollisionTracker {
 public:
  void Reset() {
    initialized_ = false;
    track_gen_ = 0u;
    prev_disturbed_coll_objs_ = 0u;
    prev_damage_ = 0.0f;
    prev_detached_mask_ = 0u;
    prev_grounded_wheels_ = 4u;
  }

  Fm3GuestCollisionEvents Step(uint64_t track_gen, uint32_t disturbed_coll_objs,
                               float player_overall_damage, uint32_t player_detached_mask,
                               float player_speed_mps, const ShiftAudioWheelState wheels[4]) {
    Fm3GuestCollisionEvents ev{};
    uint32_t grounded = 0u;
    float max_bottom_out = 0.0f;
    float max_susp_vel = 0.0f;
    uint8_t dom_surf = 0u;
    for (int i = 0; i < 4; ++i) {
      if (wheels[i].contact != 0u) {
        ++grounded;
        if (dom_surf == 0u) dom_surf = wheels[i].surface_index;
      }
      max_bottom_out = std::max(max_bottom_out, wheels[i].bottom_out_force);
      max_susp_vel = std::max(max_susp_vel, std::fabs(wheels[i].susp_vel));
    }

    if (!initialized_ || track_gen_ != track_gen) {
      initialized_ = true;
      track_gen_ = track_gen;
      prev_disturbed_coll_objs_ = disturbed_coll_objs;
      prev_damage_ = player_overall_damage;
      prev_detached_mask_ = player_detached_mask;
      prev_grounded_wheels_ = grounded;
      return ev;
    }

    const bool new_world_smash = (disturbed_coll_objs > prev_disturbed_coll_objs_);
    const float dmg_delta = std::max(0.0f, player_overall_damage - prev_damage_);
    const bool new_detach = ((player_detached_mask & ~prev_detached_mask_) != 0u);
    if (new_world_smash || dmg_delta >= 0.005f || new_detach) {
      ev.collision = true;
      ev.is_vehicle_hit = (!new_world_smash && (dmg_delta >= 0.01f || new_detach));
      // Bound impact speed strictly by true car speed (retire synthetic dmg_delta * 60.0f,
      // which clamped gentle wall-scrapes to 60.0 m/s / 134 mph).
      const float base_speed = std::max(std::fabs(player_speed_mps), 3.0f);
      ev.rel_speed_mps =
          std::clamp(new_world_smash ? base_speed * 0.65f : base_speed * 0.5f, 2.0f, 60.0f);
      ev.surface_index = dom_surf;
    }

    if (prev_grounded_wheels_ == 0u && grounded > 0u &&
        (max_bottom_out > 0.001f || max_susp_vel > 0.5f)) {
      ev.landing = true;
      ev.landing_speed_mps = std::clamp(std::max(max_susp_vel, max_bottom_out * 20.0f), 1.0f, 30.0f);
      ev.surface_index = dom_surf;
    }

    prev_disturbed_coll_objs_ = disturbed_coll_objs;
    prev_damage_ = player_overall_damage;
    prev_detached_mask_ = player_detached_mask;
    prev_grounded_wheels_ = grounded;
    return ev;
  }

 private:
  bool initialized_ = false;
  uint64_t track_gen_ = 0u;
  uint32_t prev_disturbed_coll_objs_ = 0u;
  float prev_damage_ = 0.0f;
  uint32_t prev_detached_mask_ = 0u;
  uint32_t prev_grounded_wheels_ = 4u;
};

// Verified FM3 guest VO / ducking state combining:
// 1. CAudioEngine (+1432 current, +1428 target; vtable 0x820FC804): guest driving/car duck scalar.
// 2. CMusic (+948 music_duck_gain; via *(0x82C21AB0)->+12->+8, vtable 0x820FD10C): guest music duck.
// 3. Isolated guest FMOD VO speech energy (active only when driving categories +0x400..+0x42C are
//    zeroed and during pure driving, never during pre-event 3-2-1 ambience or pause/rewind).
struct Fm3GuestVoDuckingState {
  bool ae_valid = false;
  bool music_valid = false;
  float ae_duck_current = 1.0f;
  float ae_duck_target = 1.0f;
  float music_duck_gain = 1.0f;
  bool guest_engine_ducking = false;
  bool guest_music_ducking = false;
  bool isolated_vo_speech = false;
  bool vo_ducking = false;
};

template <typename ReadU32Fn, typename ReadF32Fn>
inline Fm3GuestVoDuckingState ReadFm3GuestVoDuckingState(
    bool isolated_vo_speech_active, bool pre_event, bool is_paused, bool is_rewinding,
    ReadU32Fn&& read_u32, ReadF32Fn&& read_f32) {
  Fm3GuestVoDuckingState st{};

  uint32_t ae = 0u, ae_vtbl = 0u;
  if (read_u32(kAudioEngineSingleton, ae) && IsPlausibleGuestPtr(ae) && read_u32(ae, ae_vtbl) &&
      ae_vtbl == kAudioEngineVtable) {
    float cur = 1.0f, tgt = 1.0f;
    if (read_f32(ae + kAudioEngineDuckFadeCurrOffset, cur) &&
        read_f32(ae + kAudioEngineDuckFadeTargetOffset, tgt) && std::isfinite(cur) &&
        std::isfinite(tgt) && cur >= 0.0f && cur <= 2.0f && tgt >= 0.0f && tgt <= 2.0f) {
      st.ae_valid = true;
      st.ae_duck_current = cur;
      st.ae_duck_target = tgt;
      st.guest_engine_ducking = (cur < kVoDuckGainThreshold) || (tgt < kVoDuckGainThreshold);
    }
  }

  uint32_t def_mgr = 0u, mgr = 0u, mgr_vtbl = 0u, music = 0u, music_vtbl = 0u;
  if (read_u32(kAudioManagerDeferredSingleton, def_mgr) && IsPlausibleGuestPtr(def_mgr) &&
      read_u32(def_mgr + kAudioManagerDeferredMgrOffset, mgr) && IsPlausibleGuestPtr(mgr) &&
      read_u32(mgr, mgr_vtbl) && mgr_vtbl == kAudioManagerVtable &&
      read_u32(mgr + kAudioManagerMusicPtrOffset, music) && IsPlausibleGuestPtr(music) &&
      read_u32(music, music_vtbl) && music_vtbl == kMusicVtable) {
    float mgain = 1.0f;
    if (read_f32(music + kMusicDuckGainOffset, mgain) && std::isfinite(mgain) && mgain >= 0.0f &&
        mgain <= 2.0f) {
      st.music_valid = true;
      st.music_duck_gain = mgain;
      st.guest_music_ducking = (mgain < kVoDuckGainThreshold);
    }
  }

  // Gate isolated VO PCM energy by active driving so pre-event 3-2-1 ambience
  // (UIInGame/UI/321/321Ambience) and Pause/Rewind UI SFX never falsely assert DialogDuck.
  st.isolated_vo_speech = isolated_vo_speech_active && !pre_event && !is_paused && !is_rewinding;
  st.vo_ducking = st.guest_engine_ducking || st.guest_music_ducking || st.isolated_vo_speech;
  return st;
}

// Tracks sustained pre-mix guest FMOD audio energy while driving categories (+0x400..+0x42C)
// are isolated (IsGuestVoPassthroughActive() == true). Rejects transient UI clicks (<80 ms) and
// short countdown beeps (~150 ms) while reliably asserting on retail VO.fev lines (500..13659 ms).
class Fm3IsolatedVoEnergyTracker {
 public:
  // 256 frames at 48 kHz = 5.333 ms per block -> 48 blocks = 256 ms attack/release hold.
  static constexpr uint32_t kAttackBlocks = 48u;
  static constexpr uint32_t kReleaseBlocks = 48u;
  static constexpr float kAttackRms = 0.020f;   // ~ -34 dBFS
  static constexpr float kReleaseRms = 0.010f;  // ~ -40 dBFS

  void Reset() {
    above_blocks_ = 0u;
    below_blocks_ = 0u;
    active_ = false;
  }

  bool ObservePreMix6ChBlock(const float* interleaved_6ch, uint32_t frames, bool isolated_active) {
    if (!isolated_active || !interleaved_6ch || frames == 0u) {
      Reset();
      return false;
    }
    double sum_sq = 0.0;
    const uint32_t n_samples = frames * 6u;
    for (uint32_t i = 0u; i < n_samples; ++i) {
      const float s = interleaved_6ch[i];
      if (std::isfinite(s)) {
        sum_sq += double(s) * double(s);
      }
    }
    const float rms = static_cast<float>(std::sqrt(sum_sq / double(n_samples)));
    if (!active_) {
      if (rms >= kAttackRms) {
        ++above_blocks_;
        if (above_blocks_ >= kAttackBlocks) {
          active_ = true;
          below_blocks_ = 0u;
        }
      } else {
        above_blocks_ = 0u;
      }
    } else {
      if (rms < kReleaseRms) {
        ++below_blocks_;
        if (below_blocks_ >= kReleaseBlocks) {
          active_ = false;
          above_blocks_ = 0u;
        }
      } else {
        below_blocks_ = 0u;
      }
    }
    return active_;
  }

  bool IsActive() const { return active_; }

 private:
  uint32_t above_blocks_ = 0u;
  uint32_t below_blocks_ = 0u;
  bool active_ = false;
};

// Lightweight stereo audio sanity accumulator (RMS dBFS, peak, clipping, integrated LUFS estimate)
// used alongside optional cobalt_audio_dump_wav capture for objective Round 7 audio verification.
struct Fm3AudioSanitySummary {
  uint64_t total_frames = 0u;
  uint64_t clipped_samples = 0u;
  uint64_t non_silent_blocks = 0u;
  uint64_t native_active_blocks = 0u;
  uint64_t guest_vo_blocks = 0u;
  float peak_linear = 0.0f;
  float rms_dbfs = -120.0f;
  float peak_dbfs = -120.0f;
  float approx_lufs = -120.0f;
  float clipped_ratio = 0.0f;
  bool sane = false;
};

class Fm3AudioSanityAccumulator {
 public:
  void Reset() {
    total_frames_ = 0u;
    clipped_samples_ = 0u;
    non_silent_blocks_ = 0u;
    native_active_blocks_ = 0u;
    guest_vo_blocks_ = 0u;
    sum_sq_l_ = 0.0;
    sum_sq_r_ = 0.0;
    peak_linear_ = 0.0f;
  }

  void ObserveStereoBlock(const float* interleaved_lr, uint32_t frames, bool native_active,
                          bool vo_active) {
    if (!interleaved_lr || frames == 0u) return;
    double blk_sq = 0.0;
    for (uint32_t i = 0u; i < frames; ++i) {
      const float raw_l = std::isfinite(interleaved_lr[i * 2u]) ? interleaved_lr[i * 2u] : 0.0f;
      const float raw_r =
          std::isfinite(interleaved_lr[i * 2u + 1u]) ? interleaved_lr[i * 2u + 1u] : 0.0f;
      if (std::fabs(raw_l) >= 0.9999f) ++clipped_samples_;
      if (std::fabs(raw_r) >= 0.9999f) ++clipped_samples_;
      const float l = std::clamp(raw_l, -1.0f, 1.0f);
      const float r = std::clamp(raw_r, -1.0f, 1.0f);
      const float al = std::fabs(l);
      const float ar = std::fabs(r);
      if (al > peak_linear_) peak_linear_ = al;
      if (ar > peak_linear_) peak_linear_ = ar;
      sum_sq_l_ += double(l) * double(l);
      sum_sq_r_ += double(r) * double(r);
      blk_sq += double(l) * double(l) + double(r) * double(r);
    }
    total_frames_ += frames;
    if (blk_sq > 1e-8 * double(frames * 2u)) ++non_silent_blocks_;
    if (native_active) ++native_active_blocks_;
    if (vo_active) ++guest_vo_blocks_;
  }

  Fm3AudioSanitySummary Summarize() const {
    Fm3AudioSanitySummary out{};
    out.total_frames = total_frames_;
    out.clipped_samples = clipped_samples_;
    out.non_silent_blocks = non_silent_blocks_;
    out.native_active_blocks = native_active_blocks_;
    out.guest_vo_blocks = guest_vo_blocks_;
    out.peak_linear = peak_linear_;
    if (total_frames_ == 0u) return out;
    const double mean_l = sum_sq_l_ / double(total_frames_);
    const double mean_r = sum_sq_r_ / double(total_frames_);
    const double mean_both = 0.5 * (mean_l + mean_r);
    out.rms_dbfs = (mean_both > 1e-12) ? static_cast<float>(10.0 * std::log10(mean_both)) : -120.0f;
    out.peak_dbfs =
        (peak_linear_ > 1e-6f) ? static_cast<float>(20.0 * std::log10(double(peak_linear_))) : -120.0f;
    const double power_sum = mean_l + mean_r;
    out.approx_lufs =
        (power_sum > 1e-12) ? static_cast<float>(-0.691 + 10.0 * std::log10(power_sum)) : -120.0f;
    out.clipped_ratio = static_cast<float>(double(clipped_samples_) / double(total_frames_ * 2u));
    out.sane = (total_frames_ >= 4800u) && (out.rms_dbfs > -60.0f) && (out.rms_dbfs < -1.0f) &&
               (out.clipped_ratio < 0.01f);
    return out;
  }

 private:
  uint64_t total_frames_ = 0u;
  uint64_t clipped_samples_ = 0u;
  uint64_t non_silent_blocks_ = 0u;
  uint64_t native_active_blocks_ = 0u;
  uint64_t guest_vo_blocks_ = 0u;
  double sum_sq_l_ = 0.0;
  double sum_sq_r_ = 0.0;
  float peak_linear_ = 0.0f;
};

// Builds a guest-authoritative ShiftAudioAuthMixDesc from verified FM3 CAudioEngine
// (*(0x82C78CDC), vtbl 0x820FC804): user mixer float[8] (+992..+1020), AudioEngineConfig.xml
// category table float[16] (+1024..+1084, using saved_categories when selectively isolated),
// world_fade_scalar (+1432), sfx_slider_flag (+1440), and CMusic duck gain (+948).
// Category indices strictly match shift-engine audio::Category (0..21).
template <typename ReadU32Fn, typename ReadU8Fn, typename ReadF32Fn>
inline bool ReadFm3AuthMixDesc(const Fm3GuestCategoryIsolator& isolator, bool is_rewinding,
                               bool countdown_active, bool is_cockpit, ReadU32Fn&& read_u32,
                               ReadU8Fn&& read_u8, ReadF32Fn&& read_f32,
                               ShiftAudioAuthMixDesc& out) {
  out = {};
  uint32_t ae = 0u, vtbl = 0u;
  if (!read_u32(kAudioEngineSingleton, ae) || !IsPlausibleGuestPtr(ae)) return false;
  if (!read_u32(ae, vtbl) || vtbl != kAudioEngineVtable) return false;

  float user[8]{};
  for (uint32_t i = 0u; i < 8u; ++i) {
    float v = 1.0f;
    if (!read_f32(ae + kAudioUserMixerOffset + i * 4u, v) || !std::isfinite(v)) return false;
    user[i] = std::clamp(v, 0.0f, 2.0f);
  }

  float cat[16]{};
  const bool use_saved = isolator.IsIsolated() && isolator.IsolatedEngineAddr() == ae;
  const auto& saved = isolator.SavedCategories();
  for (uint32_t i = 0u; i < 16u; ++i) {
    if (use_saved && i < kAudioIsolateCategoryCount) {
      cat[i] = std::clamp(saved[i], 0.0f, 2.0f);
    } else {
      float v = 1.0f;
      if (!read_f32(ae + kAudioCategoryTableOffset + i * 4u, v) || !std::isfinite(v)) return false;
      cat[i] = std::clamp(v, 0.0f, 2.0f);
    }
  }

  float fade = 1.0f;
  if (!read_f32(ae + kAudioEngineDuckFadeCurrOffset, fade) || !std::isfinite(fade)) fade = 1.0f;
  fade = std::clamp(fade, 0.0f, 1.0f);

  uint8_t sfx_flag = 1u;
  (void)read_u8(ae + kAudioEngineSfxSliderFlagOffset, sfx_flag);

  // Optional CMusic duck scalar (*(0x82C21AB0)->+12->+8->+948).
  float music_duck = 1.0f;
  uint32_t def_ptr = 0u, mgr_ptr = 0u, mgr_vtbl = 0u, mus_ptr = 0u, mus_vtbl = 0u;
  if (read_u32(kAudioManagerDeferredSingleton, def_ptr) && IsPlausibleGuestPtr(def_ptr) &&
      read_u32(def_ptr + kAudioManagerDeferredMgrOffset, mgr_ptr) && IsPlausibleGuestPtr(mgr_ptr) &&
      read_u32(mgr_ptr, mgr_vtbl) && mgr_vtbl == kAudioManagerVtable &&
      read_u32(mgr_ptr + kAudioManagerMusicPtrOffset, mus_ptr) && IsPlausibleGuestPtr(mus_ptr) &&
      read_u32(mus_ptr, mus_vtbl) && mus_vtbl == kMusicVtable) {
    float md = 1.0f;
    if (read_f32(mus_ptr + kMusicDuckGainOffset, md) && std::isfinite(md)) {
      music_duck = std::clamp(md, 0.0f, 1.0f);
    }
  }

  // Exact PPC user-mixer getter products (sub_827E7AF8..sub_827E7B70):
  const float g_glob = user[0];                                          // +992 global
  const float g_ui = g_glob * user[1];                                   // +996 MenuSoundFX/UI/VO
  const float g_mus = g_glob * user[2];                                  // +1000 music
  const float g_eng = g_glob * user[3] * fade;                           // +1004 engine * fade
  const float g_opp = g_glob * user[4] * fade;                           // +1008 opponents * fade
  const float g_tyr = g_glob * user[5] * fade;                           // +1012 tyres * fade
  const float g_sfx = g_glob * ((sfx_flag != 0u) ? user[6] : user[5]) * fade;  // +1016 / +1012
  const float g_amb = g_glob * user[7] * fade;                           // +1020 ambience/car_fx

  auto clamp01 = [](float v) { return std::clamp(v, 0.0f, 1.0f); };
  out.valid = 1u;
  out.category_count = SHIFT_AUDIO_CATEGORY_COUNT;
  out.group_count = 0u;
  out.car_dsp_mode = is_rewinding ? 1u : (countdown_active ? 2u : (is_cockpit ? 3u : 0u));
  out.category_gains[0] = clamp01(cat[0] * g_eng);                 // kFocusCar (gamePlayerEngine)
  out.category_gains[1] = clamp01(cat[1] * g_opp);                 // kOppCar (gameOpponentEngine)
  out.category_gains[2] = clamp01(cat[2] * g_eng);                 // kTransmission
  out.category_gains[3] = clamp01(cat[4] * g_eng);                 // kSuperCharger
  out.category_gains[4] = clamp01(cat[5] * g_eng);                 // kTurbo
  out.category_gains[5] = clamp01(cat[3] * g_eng);                 // kEngineDamage
  out.category_gains[6] = clamp01(cat[0] * g_eng);                 // kBackfire
  out.category_gains[7] = clamp01(cat[6] * g_amb);                 // kSuspension
  out.category_gains[8] = clamp01(cat[7] * g_amb);                 // kCarWind
  out.category_gains[9] = clamp01(cat[8] * g_tyr);                 // kTire
  out.category_gains[10] = clamp01(cat[9] * g_sfx);                // kCollision
  out.category_gains[11] = clamp01(cat[10] * g_amb);               // kAmbientStatic
  out.category_gains[12] = clamp01(cat[10] * g_amb);               // kAmbientDynamic
  out.category_gains[13] = clamp01(cat[11] * g_mus * music_duck);  // kGameMusic
  out.category_gains[14] = clamp01(cat[10] * g_amb);               // kHomespaceAmbientDynamic
  out.category_gains[15] = clamp01(cat[12] * g_mus);               // kHomespaceMusic
  out.category_gains[16] = clamp01(cat[12] * g_mus);               // kMenuMusic
  out.category_gains[17] = clamp01(cat[15] * g_ui);                // kGameUI
  out.category_gains[18] = clamp01(cat[13] * g_ui);                // kVO
  out.category_gains[19] = clamp01(cat[13] * g_ui);                // kSatNav
  out.category_gains[20] = clamp01(cat[13] * g_ui);                // kDJModifier
  out.category_gains[21] = clamp01(cat[13] * g_ui);                // kRallyCoDriver
  return true;
}

// Pure gating & duration-alignment contracts for audiocapture-synchronized WAV dumping.
inline bool ShouldWriteAudioDumpBlock(bool want_wav, bool armed, bool finalized) noexcept {
  return want_wav && armed && !finalized;
}

inline int64_t ComputeAudioDumpDurationDeltaMs(uint64_t written_frames, uint64_t expected_frames,
                                               uint32_t sample_rate = 48000u) noexcept {
  if (sample_rate == 0u || expected_frames == 0u) return 0;
  const int64_t diff = static_cast<int64_t>(written_frames) - static_cast<int64_t>(expected_frames);
  return (diff * 1000) / static_cast<int64_t>(sample_rate);
}

inline bool IsAudioDumpAligned(uint64_t written_frames, uint64_t expected_frames,
                               uint32_t sample_rate = 48000u, uint32_t max_abs_delta_ms = 50u) noexcept {
  if (expected_frames == 0u || sample_rate == 0u) return true;
  const int64_t d = ComputeAudioDumpDurationDeltaMs(written_frames, expected_frames, sample_rate);
  const int64_t abs_d = (d < 0) ? -d : d;
  return abs_d <= static_cast<int64_t>(max_abs_delta_ms);
}

// Decodes a 28-byte big-endian Xbox 360 MSVC std::string (vtable/alloc +0, buf/ptr +4,
// len +20, cap +24). Rejects corrupt len/cap, oversized strings, or non-printable ASCII.
template <typename ReadU32Fn, typename ReadU8Fn>
inline bool DecodeFm3BeMsvcString(uint32_t addr, ReadU32Fn&& read_u32, ReadU8Fn&& read_u8,
                                  std::string& out, uint32_t max_len = 512u) {
  out.clear();
  if (!IsPlausibleGuestPtr(addr)) return false;
  uint32_t len = 0u, cap = 0u;
  if (!read_u32(addr + 20u, len) || !read_u32(addr + 24u, cap)) return false;
  if (len == 0u || len > cap || len > max_len || cap > 2048u) return false;
  uint32_t data_addr = addr + 4u;
  if (cap >= kMsvcStringSsoCap) {
    if (!read_u32(addr + 4u, data_addr) || !IsPlausibleGuestPtr(data_addr)) return false;
  }
  std::string tmp;
  tmp.reserve(len);
  for (uint32_t i = 0u; i < len; ++i) {
    uint8_t ch = 0u;
    if (!read_u8(data_addr + i, ch)) return false;
    if (ch < 0x20u || ch > 0x7Eu) return false;
    tmp.push_back(static_cast<char>(ch));
  }
  out = std::move(tmp);
  return true;
}

// Extracts the lowercase basename stem from a guest music path (e.g.
// "Game:\\Media\\Audio\\Music\\Logistics_Cosmonaut.xma" -> "logistics_cosmonaut"), matching
// Shift Engine MultiTitleMusicDirector::select_track_at().
inline std::string ExtractFm3TrackStemLower(std::string_view raw_path) {
  const size_t slash = raw_path.find_last_of("\\/");
  if (slash != std::string_view::npos) raw_path = raw_path.substr(slash + 1u);
  const size_t dot = raw_path.find_last_of('.');
  if (dot != std::string_view::npos) raw_path = raw_path.substr(0u, dot);
  std::string out;
  out.reserve(raw_path.size());
  for (char c : raw_path) {
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  return out;
}

// Verified FM3 UC v0.0.0.8 currently-playing music track snapshot from CMusic (0x820FD10C).
struct Fm3GuestMusicTrack {
  uint32_t layer = 0u;
  bool is_intro = false;  // true when CMusic+844 (intro ISound*) is active (sub_827F0110)
  std::string raw_path;
  std::string track_key;  // lowercase stem matching MultiTitleMusicDirector::select_track_at
};

template <typename ReadU32Fn, typename ReadU8Fn>
inline bool ReadFm3GuestMusicTrack(ReadU32Fn&& read_u32, ReadU8Fn&& read_u8,
                                   Fm3GuestMusicTrack& out) {
  out = {};
  uint32_t def_ptr = 0u, mgr_ptr = 0u, mgr_vtbl = 0u, mus_ptr = 0u, mus_vtbl = 0u;
  if (!read_u32(kAudioManagerDeferredSingleton, def_ptr) || !IsPlausibleGuestPtr(def_ptr)) {
    return false;
  }
  if (!read_u32(def_ptr + kAudioManagerDeferredMgrOffset, mgr_ptr) ||
      !IsPlausibleGuestPtr(mgr_ptr)) {
    return false;
  }
  if (!read_u32(mgr_ptr, mgr_vtbl) || mgr_vtbl != kAudioManagerVtable) return false;
  if (!read_u32(mgr_ptr + kAudioManagerMusicPtrOffset, mus_ptr) || !IsPlausibleGuestPtr(mus_ptr)) {
    return false;
  }
  if (!read_u32(mus_ptr, mus_vtbl) || mus_vtbl != kMusicVtable) return false;

  uint32_t layer = 0u;
  if (!read_u32(mus_ptr + kMusicActivePlaylistOffset, layer) || layer >= kMusicMaxLayers) {
    return false;
  }
  const uint32_t song_addr = mus_ptr + kMusicActiveSongsOffset + layer * kMusicSongStride;
  uint32_t intro_sound = 0u;
  (void)read_u32(mus_ptr + kMusicIntroSoundOffset, intro_sound);
  std::string raw;
  bool is_intro = false;
  if (IsPlausibleGuestPtr(intro_sound) &&
      DecodeFm3BeMsvcString(song_addr + kMusicSongIntroFilenameOffset, read_u32, read_u8, raw)) {
    is_intro = true;
  } else if (!DecodeFm3BeMsvcString(song_addr + kMusicSongFilenameOffset, read_u32, read_u8, raw)) {
    return false;
  }
  std::string key = ExtractFm3TrackStemLower(raw);
  if (key.empty()) return false;
  out.layer = layer;
  out.is_intro = is_intro;
  out.raw_path = std::move(raw);
  out.track_key = std::move(key);
  return true;
}

struct Fm3MusicTrackSyncDecision {
  bool should_sync = false;
  bool user_change = false;
};

inline Fm3MusicTrackSyncDecision ResolveFm3MusicTrackSyncDecision(
    std::string_view prev_track_key, const Fm3GuestMusicTrack& current) {
  if (current.track_key.empty() || current.track_key == prev_track_key) return {};
  // Automatic guest transition from "<stem>_intro" -> "<stem>" (sub_827F0110) is NOT a user skip.
  const bool is_intro_to_main =
      !current.is_intro && prev_track_key.size() == current.track_key.size() + 6u &&
      prev_track_key.ends_with("_intro") &&
      prev_track_key.compare(0u, current.track_key.size(), current.track_key) == 0;
  return {true, !prev_track_key.empty() && !is_intro_to_main};
}

}  // namespace cobalt::native_audio::fm3_audio_c7
