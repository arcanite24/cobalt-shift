#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include <shift/forzatech_render_api.h>

namespace cobalt::native_renderer::forzatech_bridge {

// Verified FM3 Ultimate Collection (v0.0.0.8, 4D53084D) Slice C6 HUD, scoring,
// race end-condition, vehicle telemetry, and Stage 4 <-> Stage 3 HUD-transmittance
// handoff logic. Every address, vtable, and byte offset was traced directly in
// .local/generated/default/cobalt_shift_recomp.*.cpp and recorded in
// config/mod/fm3-symbols.toml.
namespace fm3_hud_c6 {

// Singletons:
inline constexpr uint32_t kScoringManagerGlobal = 0x82C21100u;  // CScoringManager*
inline constexpr uint32_t kRaceManagerGlobal = 0x82C2111Cu;     // CRaceManager*
inline constexpr uint32_t kC321ComponentGlobal = 0x82C37534u;   // C321Component* (sub_822E5E98)

// C321Component (vtbl 0x820017C4, verified sub_822E5E98 / sub_822E5AE8 / sub_822E6680 /
// sub_822E6AD0 / sub_82364B38 / sub_82364C98 / sub_82365E50):
inline constexpr uint32_t kC321ComponentVtable = 0x820017C4u;
inline constexpr uint32_t kC321StartType = 4u;      // u8 (3=standing 3-2-1, 2=rolling countdown)
inline constexpr uint32_t kC321DurationS = 8u;      // f32 (4.0s for standing start)
inline constexpr uint32_t kC321ElapsedS = 16u;      // f64 elapsed countdown seconds
inline constexpr uint32_t kC321FrozenFlag = 24u;    // u8 (!=0 holds remaining at duration_s)
inline constexpr uint32_t kC321ActiveFlag = 25u;    // u8 (1 while countdown running)
inline constexpr uint32_t kC321FinishedFlag = 26u;  // u8 (1 once race starts / GO!)

// FM3 minimap blip colors in carview::ui::rgba (ARGB8888: a<<24 | r<<16 | g<<8 | b).
inline constexpr uint32_t kMinimapLeaderColorArgb = 0xFFFFD630u;    // Gold leader dot
inline constexpr uint32_t kMinimapOpponentColorArgb = 0xFFE84838u;  // High-contrast red-orange opponent dot

// IEndCondition vtables (sub_822E5028 / sub_822E2314 / sub_82276230):
inline constexpr uint32_t kEndCondNumLapsVtable = 0x82016994u;    // +4 total_laps, +8 is_p2p
inline constexpr uint32_t kEndCondUnendingVtable = 0x82001554u;
inline constexpr uint32_t kEndCondElimVtable = 0x82016944u;
inline constexpr uint32_t kEndCondTimedVtable = 0x820169ECu;

// IScoringMetric / CCarScore vtables (sub_822FE318):
inline constexpr uint32_t kMetricTimeVtable = 0x82001194u;
inline constexpr uint32_t kMetricCleanVtable = 0x82003574u;
inline constexpr uint32_t kMetricDriftVtable = 0x82017A70u;
inline constexpr uint32_t kMetricDistanceVtable = 0x82017A34u;
inline constexpr uint32_t kMetricBucketVtable = 0x82017C8Cu;

// CRaceManager -> CGameMode -> IEndCondition chain
// Verified in sub_822992E0 / sub_821F5DE8 / sub_8225AB70 / sub_82278360 / sub_822E3DD0 /
// sub_822E22B8 / sub_82276230 / sub_822110A0 / sub_82456A08:
//   *(0x82C2111C) = CRaceManager*
//   *(CRaceManager + 4) = CGameMode* (vtbl 0x8200AC48, 80B; +4 CRaceSession*, +8 IEndCondition*)
//   *(CGameMode + 8) = IEndCondition* (vtbl 0x82016994 = CNumLapsEndCondition: +4 laps, +8 p2p)
inline constexpr uint32_t kGameModeVtable = 0x8200AC48u;
inline constexpr uint32_t kRaceMgrGameModePtr = 4u;
inline constexpr uint32_t kGameModeSessionPtr = 4u;
inline constexpr uint32_t kGameModeEndCondPtr = 8u;
inline constexpr uint32_t kEndCondTotalLaps = 4u;
inline constexpr uint32_t kEndCondIsPointToPoint = 8u;
inline constexpr uint32_t kMaxPlausibleLaps = 200u;

// CScoringManager offsets:
inline constexpr uint32_t kScoringMetricsBegin = 20u;     // 0x14 std::vector<IScoringMetric*> begin
inline constexpr uint32_t kScoringMetricsEnd = 24u;       // 0x18 end
inline constexpr uint32_t kScoringHasSplitDelta = 188u;   // 0xBC u8
inline constexpr uint32_t kScoringSplitDeltaS = 192u;     // 0xC0 f64
inline constexpr uint32_t kScoringHasAheadGap = 232u;     // 0xE8 u8
inline constexpr uint32_t kScoringAheadGapS = 240u;       // 0xF0 f64
inline constexpr uint32_t kScoringHasBehindGap = 280u;    // 0x118 u8
inline constexpr uint32_t kScoringBehindGapS = 288u;      // 0x120 f64
inline constexpr uint32_t kScoringMaxMetrics = 32u;

// CCarScore / IScoringMetric offsets:
inline constexpr uint32_t kCarScoreCarPtr = 16u;          // 0x10 CCar*
inline constexpr uint32_t kCarScoreRaceTimeS = 48u;       // 0x30 f64
inline constexpr uint32_t kCarScoreLapStartTimeS = 64u;   // 0x40 f64
inline constexpr uint32_t kCarScoreLastLapTimeS = 80u;    // 0x50 f64
inline constexpr uint32_t kCarScoreBestLapTimeS = 88u;    // 0x58 f64
inline constexpr uint32_t kCarScoreLastLapClean = 96u;    // 0x60 u8
inline constexpr uint32_t kCarScoreBestLapClean = 97u;    // 0x61 u8
inline constexpr uint32_t kCarScoreCompletedLaps = 100u;  // 0x64 u32
inline constexpr uint32_t kCarScorePlace = 108u;          // 0x6C u8 (1..N)
inline constexpr uint32_t kCarScoreCurrentSector = 112u;  // 0x70 u32
inline constexpr uint32_t kCarScoreFinishedOrDnf = 144u;  // 0x90 u8

// CCar / CTrackProgress / CPitState / ICarDynamics telemetry offsets:
inline constexpr uint32_t kCarTrackProgressPtr = 11192u;  // 0x2BB8 CTrackProgress*
inline constexpr uint32_t kCarPitStatePtr = 11196u;       // 0x2BBC CPitState* (*(pit+0) != 0 => pitting)
inline constexpr uint32_t kCarHasFinishedRace = 14016u;   // u8
inline constexpr uint32_t kCarLapDirtyA = 14066u;         // u8 (sub_82302B08)
inline constexpr uint32_t kCarRewindFlag = 14067u;        // u8 active rewind flag
inline constexpr uint32_t kCarLapDirtyB = 14069u;         // u8 (sub_82302B08)
inline constexpr uint32_t kCarLapDirtyC = 14070u;         // u8 (sub_82302B08)
inline constexpr uint32_t kTrackProgressContinuousLap = 56u;  // f64

// ICarDynamics telemetry offsets (verified 32-bit u32 assists in cobalt_shift_recomp.2.cpp:77477 / 13.cpp:83764):
inline constexpr uint32_t kDynEngineDamage = 332u;        // f32 [0..1]
inline constexpr uint32_t kDynCurrentFuel = 376u;         // 0x178 f32
inline constexpr uint32_t kDynMaxFuel = 1912u;            // 0x778 f32
inline constexpr uint32_t kDynClutchDamage = 2192u;       // 0x890 f32
inline constexpr uint32_t kDynAssistTcsActive = 2668u;    // u32
inline constexpr uint32_t kDynAssistStmActive = 2680u;    // u32
inline constexpr uint32_t kDynAssistAbsFlagA = 2684u;     // u32 (&& +2948)
inline constexpr uint32_t kDynAssistAbsFlagB = 2948u;     // u32
inline constexpr uint32_t kDynTransDamage = 3036u;        // 0xBDC f32
inline constexpr uint32_t kDynWheelsBase = 3440u;         // 4 * 1040B
inline constexpr uint32_t kDynWheelStride = 1040u;
inline constexpr uint32_t kWheelTempDeltaMid = 56u;       // f32
inline constexpr uint32_t kWheelTempCore = 64u;           // f32
inline constexpr uint32_t kWheelTyreWear = 72u;           // f32 [0..1]
inline constexpr uint32_t kWheelBrakeDamage = 432u;       // f32 [0..1]
inline constexpr uint32_t kWheelSuspDamage = 440u;        // f32 [0..1]

inline bool IsPlausibleGuestPtr(uint32_t ptr) {
  return ptr >= 0x00010000u && ptr < 0xE0000000u;
}

inline bool IsKnownEndConditionVtable(uint32_t vtbl) {
  return vtbl == kEndCondNumLapsVtable || vtbl == kEndCondUnendingVtable ||
         vtbl == kEndCondElimVtable || vtbl == kEndCondTimedVtable;
}

inline bool IsKnownScoringMetricVtable(uint32_t vtbl) {
  return vtbl == kMetricTimeVtable || vtbl == kMetricCleanVtable ||
         vtbl == kMetricDriftVtable || vtbl == kMetricDistanceVtable ||
         vtbl == kMetricBucketVtable;
}

template <typename ReadU32Fn>
inline bool ReadBeF64(uint32_t addr, ReadU32Fn&& read_u32, double& out) {
  uint32_t hi = 0u, lo = 0u;
  if (!read_u32(addr + 0u, hi) || !read_u32(addr + 4u, lo)) return false;
  const uint64_t bits = (uint64_t(hi) << 32u) | uint64_t(lo);
  out = std::bit_cast<double>(bits);
  return std::isfinite(out);
}

struct Fm3EndConditionInfo {
  bool valid = false;
  uint32_t vtable = 0u;
  uint32_t total_laps = 0u;  // 0 for unending/timed/elimination; >= 1 for CNumLapsEndCondition
  bool is_point_to_point = false;
};

struct Fm3ScoringSnapshot {
  bool valid = false;
  uint32_t total_cars = 0u;
  uint32_t place = 0u;
  uint32_t completed_laps = 0u;
  uint32_t current_sector = 0u;
  bool finished_or_dnf = false;
  double race_time_s = 0.0;
  double current_lap_s = 0.0;
  double last_lap_s = 0.0;
  double best_lap_s = 0.0;
  bool has_split_delta = false;
  double split_delta_s = 0.0;
  uint32_t leader_car_addr = 0u;
  std::vector<ShiftHudLeaderboardRow> leaderboard;
};

struct Fm3PlayerHudTelemetry {
  bool valid = false;
  bool is_rewinding = false;
  bool has_finished_race = false;
  bool clean_lap = true;
  bool in_pit_lane = false;
  bool has_continuous_lap = false;
  double continuous_lap = 0.0;
  bool abs_active = false;
  bool tcs_active = false;
  bool stm_active = false;
  float fuel_fraction = 1.0f;
  float tyre_wear[4]{0.0f, 0.0f, 0.0f, 0.0f};
  float tyre_temp_c[4]{0.0f, 0.0f, 0.0f, 0.0f};
  float damage_zones[6]{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
};

// Reads live FM3 IEndCondition via CRaceManager (0x82C2111C) -> +4 CGameMode* (vtbl 0x8200AC48,
// +4 CRaceSession*, +8 IEndCondition*). Verifies CGameMode vtable and (when race_sess_addr is
// provided) that *(CGameMode + 4) matches the active session. Never substitutes a hardcoded lap count.
template <typename ReadU32Fn, typename ReadU8Fn>
inline bool ReadFm3EndCondition(uint32_t race_sess_addr, uint32_t race_mgr_global_addr,
                                ReadU32Fn&& read_u32, ReadU8Fn&& read_u8,
                                Fm3EndConditionInfo& out) {
  out = {};
  if (!IsPlausibleGuestPtr(race_mgr_global_addr)) return false;

  uint32_t race_mgr = 0u, gm_ptr = 0u, gm_vtbl = 0u, ec_ptr = 0u, vtbl = 0u;
  if (!read_u32(race_mgr_global_addr, race_mgr) || !IsPlausibleGuestPtr(race_mgr)) {
    return false;
  }
  if (!read_u32(race_mgr + kRaceMgrGameModePtr, gm_ptr) || !IsPlausibleGuestPtr(gm_ptr)) {
    return false;
  }
  if (!read_u32(gm_ptr, gm_vtbl) || gm_vtbl != kGameModeVtable) {
    return false;
  }
  if (race_sess_addr != 0u) {
    uint32_t gm_sess = 0u;
    if (!read_u32(gm_ptr + kGameModeSessionPtr, gm_sess) || gm_sess != race_sess_addr) {
      return false;
    }
  }
  if (!read_u32(gm_ptr + kGameModeEndCondPtr, ec_ptr) || !IsPlausibleGuestPtr(ec_ptr)) {
    return false;
  }
  if (!read_u32(ec_ptr, vtbl) || !IsKnownEndConditionVtable(vtbl)) {
    return false;
  }

  out.vtable = vtbl;
  if (vtbl == kEndCondNumLapsVtable) {
    uint32_t laps = 0u;
    uint8_t p2p = 0u;
    if (!read_u32(ec_ptr + kEndCondTotalLaps, laps) || laps == 0u || laps > kMaxPlausibleLaps) {
      return false;
    }
    if (!read_u8(ec_ptr + kEndCondIsPointToPoint, p2p)) return false;
    out.total_laps = (p2p != 0u) ? 1u : laps;
    out.is_point_to_point = (p2p != 0u);
  } else {
    out.total_laps = 0u;
    out.is_point_to_point = false;
  }
  out.valid = true;
  return true;
}

// Reads live CScoringManager (0x82C21100) matching player_car_addr via *(sc + 16) == player_car_addr
// (exact sub_822FE318 CScoringManager::FindForCar semantics).
template <typename ReadU32Fn, typename ReadU8Fn>
inline bool ReadFm3ScoringState(uint32_t scoring_mgr_global_addr, uint32_t player_car_addr,
                                ReadU32Fn&& read_u32, ReadU8Fn&& read_u8,
                                Fm3ScoringSnapshot& out) {
  out = {};
  if (!IsPlausibleGuestPtr(scoring_mgr_global_addr) || !IsPlausibleGuestPtr(player_car_addr)) {
    return false;
  }
  uint32_t smgr = 0u;
  if (!read_u32(scoring_mgr_global_addr, smgr) || !IsPlausibleGuestPtr(smgr)) return false;

  uint32_t sb = 0u, se = 0u;
  if (!read_u32(smgr + kScoringMetricsBegin, sb) || !read_u32(smgr + kScoringMetricsEnd, se)) {
    return false;
  }
  if (!IsPlausibleGuestPtr(sb) || se <= sb || ((se - sb) & 3u) != 0u) return false;
  const uint32_t n_sc = (se - sb) / 4u;
  if (n_sc == 0u || n_sc > kScoringMaxMetrics) return false;

  uint32_t player_sc = 0u;
  uint32_t player_idx = 0u;
  uint32_t valid_count = 0u;
  out.leaderboard.reserve(n_sc);

  for (uint32_t i = 0u; i < n_sc; ++i) {
    uint32_t sc = 0u;
    if (!read_u32(sb + i * 4u, sc) || !IsPlausibleGuestPtr(sc)) continue;
    uint32_t vtbl = 0u, car_ptr = 0u;
    if (!read_u32(sc, vtbl) || !IsKnownScoringMetricVtable(vtbl)) continue;
    if (!read_u32(sc + kCarScoreCarPtr, car_ptr) || !IsPlausibleGuestPtr(car_ptr)) continue;

    ++valid_count;
    uint8_t place_b = 0u;
    (void)read_u8(sc + kCarScorePlace, place_b);
    const int32_t place_i = (place_b >= 1u && place_b <= n_sc) ? int32_t(place_b) : int32_t(i + 1u);
    if (place_i == 1 && out.leader_car_addr == 0u) {
      out.leader_car_addr = car_ptr;
    }

    ShiftHudLeaderboardRow row{};
    row.place = place_i;
    row.is_player = (car_ptr == player_car_addr) ? 1u : 0u;
    std::snprintf(row.name, sizeof(row.name), row.is_player ? "PLAYER" : "CAR %d", place_i);
    out.leaderboard.push_back(row);

    if (car_ptr == player_car_addr) {
      player_sc = sc;
      player_idx = i;
    }
  }

  if (player_sc == 0u || valid_count == 0u) {
    out = {};
    return false;
  }

  double rt = 0.0, lap_start = 0.0, last_lap = 0.0, best_lap = 0.0;
  if (!ReadBeF64(player_sc + kCarScoreRaceTimeS, read_u32, rt) || rt < 0.0 || rt > 86400.0) {
    out = {};
    return false;
  }
  if (!ReadBeF64(player_sc + kCarScoreLapStartTimeS, read_u32, lap_start) || lap_start < 0.0 ||
      lap_start > 86400.0) {
    lap_start = 0.0;
  }
  if (!ReadBeF64(player_sc + kCarScoreLastLapTimeS, read_u32, last_lap) || last_lap < 0.0 ||
      last_lap > 86400.0) {
    last_lap = 0.0;
  }
  if (!ReadBeF64(player_sc + kCarScoreBestLapTimeS, read_u32, best_lap) || best_lap < 0.0 ||
      best_lap > 86400.0) {
    best_lap = 0.0;
  }

  uint32_t comp_laps = 0u, sector = 0u;
  uint8_t place_b = 0u, fin_b = 0u;
  (void)read_u32(player_sc + kCarScoreCompletedLaps, comp_laps);
  (void)read_u8(player_sc + kCarScorePlace, place_b);
  (void)read_u32(player_sc + kCarScoreCurrentSector, sector);
  (void)read_u8(player_sc + kCarScoreFinishedOrDnf, fin_b);

  out.valid = true;
  out.total_cars = valid_count;
  out.place = (place_b >= 1u && place_b <= valid_count) ? uint32_t(place_b) : (player_idx + 1u);
  out.completed_laps = std::min<uint32_t>(comp_laps, kMaxPlausibleLaps);
  out.current_sector = sector;
  out.finished_or_dnf = (fin_b != 0u);
  out.race_time_s = rt;
  out.current_lap_s = (rt >= lap_start) ? (rt - lap_start) : 0.0;
  out.last_lap_s = last_lap;
  out.best_lap_s = best_lap;

  uint8_t has_sd = 0u;
  double sd = 0.0;
  if (read_u8(smgr + kScoringHasSplitDelta, has_sd) && has_sd != 0u &&
      ReadBeF64(smgr + kScoringSplitDeltaS, read_u32, sd) && std::fabs(sd) < 3600.0) {
    out.has_split_delta = true;
    out.split_delta_s = sd;
  }
  return true;
}

// Reads live player CCar + CTrackProgress + CPitState + ICarDynamics HUD telemetry.
template <typename ReadU32Fn, typename ReadU8Fn, typename ReadF32Fn>
inline bool ReadFm3PlayerTelemetry(uint32_t car_addr, uint32_t dyn_addr, float body_overall_damage,
                                   ReadU32Fn&& read_u32, ReadU8Fn&& read_u8, ReadF32Fn&& read_f32,
                                   Fm3PlayerHudTelemetry& out) {
  out = {};
  if (!IsPlausibleGuestPtr(car_addr) || !IsPlausibleGuestPtr(dyn_addr)) return false;

  uint8_t fin = 0u, d_a = 0u, rw = 0u, d_b = 0u, d_c = 0u;
  if (!read_u8(car_addr + kCarHasFinishedRace, fin) ||
      !read_u8(car_addr + kCarLapDirtyA, d_a) ||
      !read_u8(car_addr + kCarRewindFlag, rw) ||
      !read_u8(car_addr + kCarLapDirtyB, d_b) ||
      !read_u8(car_addr + kCarLapDirtyC, d_c)) {
    return false;
  }
  out.has_finished_race = (fin != 0u);
  out.is_rewinding = (rw != 0u);
  out.clean_lap = (d_a == 0u && d_b == 0u && d_c == 0u);

  uint32_t pit_ptr = 0u, pit_flag = 0u;
  if (read_u32(car_addr + kCarPitStatePtr, pit_ptr) && IsPlausibleGuestPtr(pit_ptr) &&
      read_u32(pit_ptr, pit_flag)) {
    out.in_pit_lane = (pit_flag != 0u);
  }

  uint32_t tp_ptr = 0u;
  double cont_lap = 0.0;
  if (read_u32(car_addr + kCarTrackProgressPtr, tp_ptr) && IsPlausibleGuestPtr(tp_ptr) &&
      ReadBeF64(tp_ptr + kTrackProgressContinuousLap, read_u32, cont_lap) &&
      cont_lap >= -2.0 && cont_lap <= double(kMaxPlausibleLaps + 2u)) {
    out.has_continuous_lap = true;
    out.continuous_lap = cont_lap;
  }

  // Verified 32-bit u32 assist indicators on ICarDynamics.
  uint32_t tcs_u = 0u, stm_u = 0u, abs_a = 0u, abs_b = 0u;
  if (read_u32(dyn_addr + kDynAssistTcsActive, tcs_u)) out.tcs_active = (tcs_u != 0u);
  if (read_u32(dyn_addr + kDynAssistStmActive, stm_u)) out.stm_active = (stm_u != 0u);
  if (read_u32(dyn_addr + kDynAssistAbsFlagA, abs_a) &&
      read_u32(dyn_addr + kDynAssistAbsFlagB, abs_b)) {
    out.abs_active = (abs_a != 0u && abs_b != 0u);
  }

  float cur_fuel = 0.0f, max_fuel = 0.0f;
  if (read_f32(dyn_addr + kDynCurrentFuel, cur_fuel) &&
      read_f32(dyn_addr + kDynMaxFuel, max_fuel) &&
      std::isfinite(cur_fuel) && std::isfinite(max_fuel) && max_fuel > 1e-4f) {
    out.fuel_fraction = std::clamp(cur_fuel / max_fuel, 0.0f, 1.0f);
  }

  auto read_clamped_01 = [&](uint32_t addr) -> float {
    float v = 0.0f;
    if (read_f32(addr, v) && std::isfinite(v)) return std::clamp(v, 0.0f, 1.0f);
    return 0.0f;
  };
  float max_brake_dmg = 0.0f, max_susp_dmg = 0.0f;
  for (uint32_t w = 0u; w < 4u; ++w) {
    const uint32_t wa = dyn_addr + kDynWheelsBase + w * kDynWheelStride;
    out.tyre_wear[w] = read_clamped_01(wa + kWheelTyreWear);
    float core = 0.0f, delta = 0.0f;
    if (read_f32(wa + kWheelTempCore, core) && read_f32(wa + kWheelTempDeltaMid, delta) &&
        std::isfinite(core) && std::isfinite(delta)) {
      const float t_val = core + delta;
      if (t_val > -50.0f && t_val < 1000.0f) {
        out.tyre_temp_c[w] = t_val;
      }
    }
    max_brake_dmg = std::max(max_brake_dmg, read_clamped_01(wa + kWheelBrakeDamage));
    max_susp_dmg = std::max(max_susp_dmg, read_clamped_01(wa + kWheelSuspDamage));
  }
  out.damage_zones[0] = read_clamped_01(dyn_addr + kDynEngineDamage);
  out.damage_zones[1] = read_clamped_01(dyn_addr + kDynTransDamage);
  out.damage_zones[2] = read_clamped_01(dyn_addr + kDynClutchDamage);
  out.damage_zones[3] = max_brake_dmg;
  out.damage_zones[4] = max_susp_dmg;
  out.damage_zones[5] = std::isfinite(body_overall_damage)
                            ? std::clamp(body_overall_damage, 0.0f, 1.0f)
                            : 0.0f;
  out.valid = true;
  return true;
}

struct Fm3CountdownState {
  bool valid = false;
  uint8_t countdown_digit = 0u;      // 0=none, 3/2/1=countdown digits, 4=GO!
  float remaining_s = 0.0f;
  float countdown_progress_01 = 0.0f;
};

// Reads live FM3 3-2-1 / GO! countdown from C321Component (*(0x82C37534), vtbl 0x820017C4).
// Exact sub_822E5AE8 (GetRemainingTime) & sub_82364C98 (CHud countdown thresholds):
//   - Only active for start_type == 3 (standing start) or start_type == 2 with duration > 0.
//   - While active_flag != 0 && finished_flag == 0 && remaining in (0, 3]:
//       (2, 3] -> 3, (1, 2] -> 2, (0, 1] -> 1.
//   - Once finished_flag != 0 (or active_flag != 0 && remaining <= 0) and race_time_s in [0, 1.0):
//       countdown_digit = 4 ("GO!").
template <typename ReadU32Fn, typename ReadU8Fn, typename ReadF32Fn>
inline bool ReadFm3CountdownState(uint32_t c321_global_addr, double race_time_s,
                                  ReadU32Fn&& read_u32, ReadU8Fn&& read_u8, ReadF32Fn&& read_f32,
                                  Fm3CountdownState& out) {
  out = {};
  if (!IsPlausibleGuestPtr(c321_global_addr)) return false;

  uint32_t c321 = 0u, vtbl = 0u;
  if (!read_u32(c321_global_addr, c321) || !IsPlausibleGuestPtr(c321)) return false;
  if (!read_u32(c321, vtbl) || vtbl != kC321ComponentVtable) return false;

  uint8_t start_type = 0u, frozen = 0u, active = 0u, finished = 0u;
  float duration_s = 0.0f;
  double elapsed_s = 0.0;
  if (!read_u8(c321 + kC321StartType, start_type) ||
      !read_f32(c321 + kC321DurationS, duration_s) ||
      !ReadBeF64(c321 + kC321ElapsedS, read_u32, elapsed_s) ||
      !read_u8(c321 + kC321FrozenFlag, frozen) ||
      !read_u8(c321 + kC321ActiveFlag, active) ||
      !read_u8(c321 + kC321FinishedFlag, finished)) {
    return false;
  }
  if (!std::isfinite(duration_s) || duration_s < 0.0f || duration_s > 30.0f) return false;
  if (!std::isfinite(elapsed_s) || elapsed_s < -1.0 || elapsed_s > 86400.0) return false;

  out.valid = true;
  const bool has_321_start = (start_type == 3u) || (start_type == 2u && duration_s > 0.0f);
  if (!has_321_start) return true;

  // Exact sub_822E5AE8 remaining time calculation.
  const float rem = (frozen != 0u)
                        ? duration_s
                        : std::clamp(float(double(duration_s) - elapsed_s), 0.0f, duration_s);
  out.remaining_s = rem;

  if (active != 0u && finished == 0u && frozen == 0u && rem > 0.0f && rem <= 3.0f) {
    if (rem > 2.0f) {
      out.countdown_digit = 3u;
      out.countdown_progress_01 = std::clamp(3.0f - rem, 0.0f, 1.0f);
    } else if (rem > 1.0f) {
      out.countdown_digit = 2u;
      out.countdown_progress_01 = std::clamp(2.0f - rem, 0.0f, 1.0f);
    } else {
      out.countdown_digit = 1u;
      out.countdown_progress_01 = std::clamp(1.0f - rem, 0.0f, 1.0f);
    }
  } else if ((finished != 0u || (active != 0u && frozen == 0u && rem <= 0.0f)) &&
             std::isfinite(race_time_s) && race_time_s >= 0.0 && race_time_s < 1.0) {
    out.countdown_digit = 4u;  // "GO!"
    out.countdown_progress_01 = std::clamp(float(race_time_s), 0.0f, 1.0f);
  }
  return true;
}

// Populates ShiftMinimapBlip[] from live non-player cars with high-contrast ARGB colors so
// opponent and race-leader dots remain clearly distinguishable over the gray track ribbon.
inline uint32_t BuildFm3MinimapBlips(const ShiftCarState* cars, uint32_t car_count,
                                     uint32_t leader_car_addr, ShiftMinimapBlip* out_blips,
                                     uint32_t max_blips) {
  if (!cars || !out_blips || car_count == 0u || max_blips == 0u) return 0u;
  uint32_t bc = 0u;
  for (uint32_t i = 0u; i < car_count && bc < max_blips; ++i) {
    if (cars[i].is_player != 0u) continue;
    auto& b = out_blips[bc++];
    b = {};
    b.world_x = cars[i].position[0];
    b.world_y = float(cars[i].position[1]);
    b.world_z = cars[i].position[2];
    const bool is_leader =
        (leader_car_addr != 0u && cars[i].stable_id == uint64_t(leader_car_addr));
    b.kind = is_leader ? 2u : 1u;
    b.color_rgba = is_leader ? kMinimapLeaderColorArgb : kMinimapOpponentColorArgb;
  }
  return bc;
}

// Populates ShiftDrivingHudState + ShiftCircuitHudExt from verified guest scoring, end-condition,
// and vehicle telemetry without any hardcoded lap count fallback.
inline void ApplyFm3HudAndCircuitExt(const Fm3EndConditionInfo& ec,
                                     const Fm3ScoringSnapshot& sc,
                                     const Fm3PlayerHudTelemetry& tel,
                                     bool has_digital_gauge,
                                     ShiftDrivingHudState& hud,
                                     ShiftCircuitHudExt& ext) {
  if (ec.valid) {
    hud.total_laps = int32_t(ec.total_laps);
    hud.circuit = ec.is_point_to_point ? 0u : 1u;
  } else {
    hud.total_laps = 0;
  }

  if (sc.valid) {
    hud.total_cars = int32_t(sc.total_cars);
    hud.place = int32_t(sc.place);
    hud.race_time_s = sc.race_time_s;
    hud.current_lap_s = sc.current_lap_s;
    hud.last_lap_s = sc.last_lap_s;
    hud.best_lap_s = sc.best_lap_s;
    // Exact FM3 CNumLapsEndCondition::GetCurrentText (sub_822E51E0):
    //   circuit: cur_lap = min(int32(floor(continuous_lap) + 1.0f), total_laps).
    //   Behind the S/F line on the starting grid (continuous_lap < 0.0), floor(-0.05) + 1 == 0
    //   -> retail displays "LAPS 0/3" until crossing the start/finish line ("LAPS 1/3").
    //   point-to-point: progress_01 = clamp(continuous_lap, 0..1), circuit = 0.
    int32_t cur_lap = int32_t(sc.completed_laps) + 1;
    if (tel.has_continuous_lap) {
      if (ec.valid && ec.is_point_to_point) {
        hud.progress_01 = float(std::clamp(tel.continuous_lap, 0.0, 1.0));
        cur_lap = 0;
      } else {
        cur_lap = int32_t(std::floor(tel.continuous_lap)) + 1;
        if (tel.continuous_lap >= 0.0) {
          const double frac = tel.continuous_lap - std::floor(tel.continuous_lap);
          hud.progress_01 = float(std::clamp(frac, 0.0, 1.0));
        } else {
          hud.progress_01 = 0.0f;
        }
      }
    }
    if (hud.total_laps > 0) {
      cur_lap = std::clamp(cur_lap, 0, hud.total_laps);
    } else if (cur_lap < 0) {
      cur_lap = 0;
    }
    hud.lap = cur_lap;
  }

  ext = {};
  ext.fuel_fraction = tel.valid ? tel.fuel_fraction : 1.0f;
  for (int i = 0; i < 4; ++i) {
    ext.tyre_wear[i] = tel.tyre_wear[i];
    ext.tyre_temp_c[i] = tel.tyre_temp_c[i];
  }
  for (int i = 0; i < 6; ++i) {
    ext.damage_zones[i] = tel.damage_zones[i];
  }
  ext.clean_lap = tel.clean_lap ? 1u : 0u;
  ext.in_pit_lane = tel.in_pit_lane ? 1u : 0u;
  ext.sector_index = static_cast<uint8_t>(std::min<uint32_t>(sc.current_sector, 255u));
  ext.digital_gauge_mode = has_digital_gauge ? 1u : 0u;
  ext.lap_split_delta_s = sc.has_split_delta ? float(sc.split_delta_s) : 0.0f;
  ext.best_lap_s = float(sc.best_lap_s);
  ext.last_lap_s = float(sc.last_lap_s);
  ext.challenge_mode = 0u;  // ABI v26: standard FM3 circuit race (Rivals/TopGear fields zeroed).

  hud.abs_active = tel.abs_active ? 1u : 0u;
  hud.tcs_active = tel.tcs_active ? 1u : 0u;
  hud.stm_active = tel.stm_active ? 1u : 0u;
}

// Pure Stage 4 <-> Stage 3 HUD-before-scene transmittance state machine.
// Ensures Stage 4 pure-driving bypass activates only after 15 continuous pure-driving frames
// (never during Pause, Rewind, Pre-Race, Post-Race, Photo Mode, or Showroom) and holds the
// Native HUD overlay for up to 2 frames on exit until Xenos UI4 produces req_has_hud == true.
struct Stage4ExitHoldPolicy {
  static constexpr uint32_t kEnterStableFrames = 15u;
  static constexpr uint32_t kExitHoldMaxFrames = 2u;

  uint32_t stable_frames = 0u;
  uint32_t exit_hold_left = 0u;
  bool stage4_active = false;

  static bool IsPureDrivingStage4(bool valid_3d, bool is_showroom, bool is_paused,
                                  bool is_rewinding, bool player_finished,
                                  uint32_t game_mode, uint32_t car_count) {
    return valid_3d && !is_showroom && !is_paused && !is_rewinding && !player_finished &&
           (game_mode == 0u) && (car_count > 0u);
  }

  void Reset() {
    stable_frames = 0u;
    exit_hold_left = 0u;
    stage4_active = false;
  }

  // Called once per VdSwap in ObserveVdSwap; returns whether full Stage 4 bypass should be active.
  bool StepVdSwap(bool can_bypass, uint32_t compare_mode, uint32_t bypass_stage,
                  bool pure_driving_stage4) {
    const bool eligible =
        can_bypass && (compare_mode == 0u) && (bypass_stage >= 4u) && pure_driving_stage4;
    if (eligible) {
      if (stable_frames < kEnterStableFrames) ++stable_frames;
      const bool now_active = (stable_frames >= kEnterStableFrames);
      stage4_active = now_active;
      exit_hold_left = 0u;
      return now_active;
    }
    if (stage4_active) {
      exit_hold_left = kExitHoldMaxFrames;
    }
    stable_frames = 0u;
    stage4_active = false;
    return false;
  }

  // Called in OnPrepareSwap; returns true while briefly holding native HUD until Xenos UI4 resumes.
  bool ConsumeExitHoldForSwap(bool req_has_hud) {
    if (req_has_hud) {
      exit_hold_left = 0u;
      return false;
    }
    if (exit_hold_left > 0u) {
      --exit_hold_left;
      return true;
    }
    return false;
  }
};

}  // namespace fm3_hud_c6
}  // namespace cobalt::native_renderer::forzatech_bridge
