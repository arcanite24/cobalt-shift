#include "native_renderer/forzatech_bridge/bridge_view_policy.h"
#include "native_renderer/forzatech_bridge/fm3_hud_c6.h"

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

using namespace cobalt::native_renderer::forzatech_bridge;
using namespace cobalt::native_renderer::forzatech_bridge::fm3_hud_c6;

struct FakeGuestMem {
  std::unordered_map<uint32_t, uint8_t> bytes;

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

  void WriteBeF64(uint32_t addr, double v) {
    const uint64_t bits = std::bit_cast<uint64_t>(v);
    WriteBeU32(addr + 0u, static_cast<uint32_t>(bits >> 32u));
    WriteBeU32(addr + 4u, static_cast<uint32_t>(bits & 0xFFFFFFFFu));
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
};

bool Near(double a, double b, double eps = 1e-4) {
  return std::fabs(a - b) <= eps;
}

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      return false;                                                        \
    }                                                                      \
  } while (0)

bool TestEndConditionPositiveAndNC2() {
  FakeGuestMem mem;
  constexpr uint32_t kMgr = 0x20030000u;
  constexpr uint32_t kGm = 0x20010000u;
  constexpr uint32_t kSess = 0x20000000u;
  constexpr uint32_t kEc = 0x20020000u;

  mem.WriteBeU32(kRaceManagerGlobal, kMgr);
  mem.WriteBeU32(kMgr + kRaceMgrGameModePtr, kGm);
  mem.WriteBeU32(kGm, kGameModeVtable);
  mem.WriteBeU32(kGm + kGameModeSessionPtr, kSess);
  mem.WriteBeU32(kGm + kGameModeEndCondPtr, kEc);
  mem.WriteBeU32(kEc, kEndCondNumLapsVtable);
  mem.WriteBeU32(kEc + kEndCondTotalLaps, 5u);
  mem.WriteU8(kEc + kEndCondIsPointToPoint, 0u);

  auto rd32 = [&](uint32_t a, uint32_t& o) { return mem.ReadU32(a, o); };
  auto rd8 = [&](uint32_t a, uint8_t& o) { return mem.ReadU8(a, o); };

  Fm3EndConditionInfo ec{};
  CHECK(ReadFm3EndCondition(kSess, kRaceManagerGlobal, rd32, rd8, ec));
  CHECK(ec.valid && ec.total_laps == 5u && !ec.is_point_to_point);

  // Point-to-point forces total_laps = 1, is_point_to_point = true.
  mem.WriteU8(kEc + kEndCondIsPointToPoint, 1u);
  CHECK(ReadFm3EndCondition(kSess, kRaceManagerGlobal, rd32, rd8, ec));
  CHECK(ec.valid && ec.total_laps == 1u && ec.is_point_to_point);

  // Direct CRaceManager walk with race_sess_addr == 0 (Unending = 0 laps).
  mem.WriteBeU32(kEc, kEndCondUnendingVtable);
  CHECK(ReadFm3EndCondition(/*race_sess_addr=*/0u, kRaceManagerGlobal, rd32, rd8, ec));
  CHECK(ec.valid && ec.total_laps == 0u && !ec.is_point_to_point);

  // NC-C6-2a: wrong CGameMode vtable or mismatched CRaceSession fails cleanly!
  mem.WriteBeU32(kEc, kEndCondNumLapsVtable);
  mem.WriteU8(kEc + kEndCondIsPointToPoint, 0u);
  mem.WriteBeU32(kGm, 0x11223344u);
  CHECK(!ReadFm3EndCondition(kSess, kRaceManagerGlobal, rd32, rd8, ec));
  CHECK(!ec.valid && ec.total_laps == 0u);
  mem.WriteBeU32(kGm, kGameModeVtable);
  CHECK(!ReadFm3EndCondition(kSess + 0x100u, kRaceManagerGlobal, rd32, rd8, ec));
  CHECK(!ec.valid && ec.total_laps == 0u);

  // NC-C6-2b: corrupted IEndCondition vtable or invalid total_laps fails cleanly (never returns 3!).
  mem.WriteBeU32(kEc, 0xDEADBEEFu);
  CHECK(!ReadFm3EndCondition(kSess, kRaceManagerGlobal, rd32, rd8, ec));
  CHECK(!ec.valid && ec.total_laps == 0u);

  mem.WriteBeU32(kEc, kEndCondNumLapsVtable);
  mem.WriteBeU32(kEc + kEndCondTotalLaps, 0u);
  CHECK(!ReadFm3EndCondition(kSess, kRaceManagerGlobal, rd32, rd8, ec));
  CHECK(!ec.valid && ec.total_laps == 0u);
  return true;
}

bool TestScoringStateAndNC3() {
  FakeGuestMem mem;
  constexpr uint32_t kMgr = 0x21000000u;
  constexpr uint32_t kVec = 0x21010000u;
  constexpr uint32_t kSc0 = 0x21020000u;
  constexpr uint32_t kSc1 = 0x21030000u;
  constexpr uint32_t kSc2 = 0x21040000u;
  constexpr uint32_t kCarLeader = 0x30001000u;
  constexpr uint32_t kCarPlayer = 0x30002000u;
  constexpr uint32_t kCarBack = 0x30003000u;

  mem.WriteBeU32(kScoringManagerGlobal, kMgr);
  mem.WriteBeU32(kMgr + kScoringMetricsBegin, kVec);
  mem.WriteBeU32(kMgr + kScoringMetricsEnd, kVec + 12u);
  mem.WriteBeU32(kVec + 0u, kSc0);
  mem.WriteBeU32(kVec + 4u, kSc1);
  mem.WriteBeU32(kVec + 8u, kSc2);
  mem.WriteU8(kMgr + kScoringHasSplitDelta, 1u);
  mem.WriteBeF64(kMgr + kScoringSplitDeltaS, -0.412);

  auto write_sc = [&](uint32_t sc, uint32_t vtbl, uint32_t car, uint8_t place, uint32_t comp_laps,
                      double rt, double lap_start, double last_lap, double best_lap,
                      uint32_t sector, uint8_t fin) {
    mem.WriteBeU32(sc, vtbl);
    mem.WriteBeU32(sc + kCarScoreCarPtr, car);
    mem.WriteBeF64(sc + kCarScoreRaceTimeS, rt);
    mem.WriteBeF64(sc + kCarScoreLapStartTimeS, lap_start);
    mem.WriteBeF64(sc + kCarScoreLastLapTimeS, last_lap);
    mem.WriteBeF64(sc + kCarScoreBestLapTimeS, best_lap);
    mem.WriteBeU32(sc + kCarScoreCompletedLaps, comp_laps);
    mem.WriteU8(sc + kCarScorePlace, place);
    mem.WriteBeU32(sc + kCarScoreCurrentSector, sector);
    mem.WriteU8(sc + kCarScoreFinishedOrDnf, fin);
  };
  write_sc(kSc0, kMetricTimeVtable, kCarLeader, 1u, 1u, 95.5, 62.0, 62.0, 62.0, 2u, 0u);
  write_sc(kSc1, kMetricTimeVtable, kCarPlayer, 2u, 1u, 97.25, 63.5, 63.5, 63.5, 1u, 0u);
  write_sc(kSc2, kMetricCleanVtable, kCarBack, 3u, 1u, 99.0, 65.0, 65.0, 65.0, 1u, 0u);

  auto rd32 = [&](uint32_t a, uint32_t& o) { return mem.ReadU32(a, o); };
  auto rd8 = [&](uint32_t a, uint8_t& o) { return mem.ReadU8(a, o); };

  Fm3ScoringSnapshot snap{};
  CHECK(ReadFm3ScoringState(kScoringManagerGlobal, kCarPlayer, rd32, rd8, snap));
  CHECK(snap.valid);
  CHECK(snap.total_cars == 3u && snap.place == 2u);
  CHECK(snap.leader_car_addr == kCarLeader);
  CHECK(snap.completed_laps == 1u && snap.current_sector == 1u);
  CHECK(Near(snap.race_time_s, 97.25));
  CHECK(Near(snap.current_lap_s, 33.75));
  CHECK(Near(snap.last_lap_s, 63.5));
  CHECK(Near(snap.best_lap_s, 63.5));
  CHECK(snap.has_split_delta && Near(snap.split_delta_s, -0.412));
  CHECK(snap.leaderboard.size() == 3u && snap.leaderboard[1].is_player == 1u);

  // NC-C6-3: NaN race_time_s rejected cleanly.
  mem.WriteBeF64(kSc1 + kCarScoreRaceTimeS, std::nan(""));
  CHECK(!ReadFm3ScoringState(kScoringManagerGlobal, kCarPlayer, rd32, rd8, snap));
  CHECK(!snap.valid);

  // NC-C6-3: Unrecognized metric vtable rejected cleanly.
  mem.WriteBeF64(kSc1 + kCarScoreRaceTimeS, 97.25);
  mem.WriteBeU32(kSc1, 0xCAFEBABEu);
  CHECK(!ReadFm3ScoringState(kScoringManagerGlobal, kCarPlayer, rd32, rd8, snap));
  CHECK(!snap.valid);
  return true;
}

bool TestTelemetryAndCircuitExt() {
  FakeGuestMem mem;
  constexpr uint32_t kCar = 0x31000000u;
  constexpr uint32_t kDyn = 0x31100000u;
  constexpr uint32_t kTp = 0x31200000u;
  constexpr uint32_t kPit = 0x31300000u;

  mem.WriteU8(kCar + kCarHasFinishedRace, 0u);
  mem.WriteU8(kCar + kCarLapDirtyA, 0u);
  mem.WriteU8(kCar + kCarRewindFlag, 0u);
  mem.WriteU8(kCar + kCarLapDirtyB, 1u);  // Dirty lap B -> clean_lap = false!
  mem.WriteU8(kCar + kCarLapDirtyC, 0u);
  mem.WriteBeU32(kCar + kCarTrackProgressPtr, kTp);
  mem.WriteBeU32(kCar + kCarPitStatePtr, kPit);
  mem.WriteBeU32(kPit, 1u);  // In pit lane!
  mem.WriteBeF64(kTp + kTrackProgressContinuousLap, 1.35);

  mem.WriteBeF32(kDyn + kDynCurrentFuel, 30.0f);
  mem.WriteBeF32(kDyn + kDynMaxFuel, 60.0f);
  mem.WriteBeF32(kDyn + kDynEngineDamage, 0.25f);
  mem.WriteBeF32(kDyn + kDynTransDamage, 0.10f);
  mem.WriteBeF32(kDyn + kDynClutchDamage, 0.05f);
  mem.WriteBeU32(kDyn + kDynAssistTcsActive, 1u);
  mem.WriteBeU32(kDyn + kDynAssistStmActive, 0u);
  mem.WriteBeU32(kDyn + kDynAssistAbsFlagA, 1u);
  mem.WriteBeU32(kDyn + kDynAssistAbsFlagB, 1u);
  for (uint32_t w = 0u; w < 4u; ++w) {
    const uint32_t wa = kDyn + kDynWheelsBase + w * kDynWheelStride;
    mem.WriteBeF32(wa + kWheelTempCore, 70.0f + float(w) * 2.0f);
    mem.WriteBeF32(wa + kWheelTempDeltaMid, 12.5f);
    mem.WriteBeF32(wa + kWheelTyreWear, 0.10f * float(w + 1u));
    mem.WriteBeF32(wa + kWheelBrakeDamage, 0.05f * float(w + 1u));
    mem.WriteBeF32(wa + kWheelSuspDamage, 0.08f * float(w + 1u));
  }

  auto rd32 = [&](uint32_t a, uint32_t& o) { return mem.ReadU32(a, o); };
  auto rd8 = [&](uint32_t a, uint8_t& o) { return mem.ReadU8(a, o); };
  auto rdf = [&](uint32_t a, float& o) { return mem.ReadF32(a, o); };

  Fm3PlayerHudTelemetry tel{};
  CHECK(ReadFm3PlayerTelemetry(kCar, kDyn, 0.42f, rd32, rd8, rdf, tel));
  CHECK(tel.valid && !tel.is_rewinding && !tel.has_finished_race);
  CHECK(!tel.clean_lap && tel.in_pit_lane);
  CHECK(tel.tcs_active && !tel.stm_active && tel.abs_active);
  CHECK(Near(tel.fuel_fraction, 0.5));
  CHECK(Near(tel.tyre_temp_c[0], 82.5) && Near(tel.tyre_wear[3], 0.4));
  CHECK(Near(tel.damage_zones[0], 0.25) && Near(tel.damage_zones[3], 0.20) &&
        Near(tel.damage_zones[4], 0.32) && Near(tel.damage_zones[5], 0.42));

  Fm3EndConditionInfo ec{true, kEndCondNumLapsVtable, 5u, false};
  Fm3ScoringSnapshot sc{};
  sc.valid = true;
  sc.total_cars = 8u;
  sc.place = 3u;
  sc.completed_laps = 1u;
  sc.current_sector = 2u;
  sc.race_time_s = 80.0;
  sc.current_lap_s = 20.0;
  sc.best_lap_s = 60.0;
  sc.last_lap_s = 60.0;
  sc.has_split_delta = true;
  sc.split_delta_s = +0.25;

  ShiftDrivingHudState hud{};
  ShiftCircuitHudExt ext{};
  ApplyFm3HudAndCircuitExt(ec, sc, tel, /*has_digital_gauge=*/true, hud, ext);
  CHECK(hud.place == 3 && hud.total_cars == 8 && hud.lap == 2 && hud.total_laps == 5);
  CHECK(Near(hud.progress_01, 0.35));
  CHECK(hud.abs_active == 1u && hud.tcs_active == 1u && hud.stm_active == 0u);
  CHECK(ext.clean_lap == 0u && ext.in_pit_lane == 1u && ext.sector_index == 2u);
  CHECK(ext.digital_gauge_mode == 1u && Near(ext.fuel_fraction, 0.5));
  CHECK(Near(ext.lap_split_delta_s, 0.25));

  // Retail FM3 pre-S/F starting grid rule (sub_822E51E0): continuous_lap < 0.0 -> LAPS 0/3!
  Fm3PlayerHudTelemetry grid_tel = tel;
  grid_tel.continuous_lap = -0.04;
  Fm3EndConditionInfo ec3{true, kEndCondNumLapsVtable, 3u, false};
  sc.completed_laps = 0u;
  ShiftDrivingHudState grid_hud{};
  ShiftCircuitHudExt grid_ext{};
  ApplyFm3HudAndCircuitExt(ec3, sc, grid_tel, false, grid_hud, grid_ext);
  CHECK(grid_hud.lap == 0 && grid_hud.total_laps == 3 && Near(grid_hud.progress_01, 0.0));

  // Crossing S/F line (continuous_lap >= 0.0) advances to LAPS 1/3!
  grid_tel.continuous_lap = 0.02;
  ApplyFm3HudAndCircuitExt(ec3, sc, grid_tel, false, grid_hud, grid_ext);
  CHECK(grid_hud.lap == 1 && grid_hud.total_laps == 3 && Near(grid_hud.progress_01, 0.02));
  return true;
}

bool TestStage4TransmittanceAndNC1_NC4_NC5() {
  // NC-C6-4: Pause, Rewind, Pre-race (game_mode=2), Finished, or Showroom MUST disable Stage 4.
  CHECK(Stage4ExitHoldPolicy::IsPureDrivingStage4(true, false, false, false, false, 0u, 8u));
  CHECK(!Stage4ExitHoldPolicy::IsPureDrivingStage4(true, false, true, false, false, 0u, 8u));   // paused
  CHECK(!Stage4ExitHoldPolicy::IsPureDrivingStage4(true, false, false, true, false, 0u, 8u));   // rewind
  CHECK(!Stage4ExitHoldPolicy::IsPureDrivingStage4(true, false, false, false, true, 0u, 8u));   // finished
  CHECK(!Stage4ExitHoldPolicy::IsPureDrivingStage4(true, false, false, false, false, 2u, 8u));  // pre-race
  CHECK(!Stage4ExitHoldPolicy::IsPureDrivingStage4(true, true, false, false, false, 0u, 8u));   // showroom

  // Stage 4 hysteresis + 2-frame exit hold until Xenos HUD transmittance (req_has_hud) resumes.
  Stage4ExitHoldPolicy pol{};
  for (uint32_t i = 0u; i < 14u; ++i) {
    CHECK(!pol.StepVdSwap(true, 0u, 4u, true));
  }
  CHECK(pol.StepVdSwap(true, 0u, 4u, true));  // 15th stable frame enters Stage 4

  // Pause triggers Stage 4 -> Stage 3 exit; hold native HUD max 2 frames while req_has_hud==false.
  CHECK(!pol.StepVdSwap(true, 0u, 4u, false));
  CHECK(pol.ConsumeExitHoldForSwap(/*req_has_hud=*/false));
  CHECK(pol.ConsumeExitHoldForSwap(/*req_has_hud=*/false));
  CHECK(!pol.ConsumeExitHoldForSwap(/*req_has_hud=*/false));  // cap at 2 frames!

  // Re-enter Stage 4, then exit when Xenos UI4 immediately supplies req_has_hud=true -> 0 hold!
  for (uint32_t i = 0u; i < 15u; ++i) (void)pol.StepVdSwap(true, 0u, 4u, true);
  CHECK(pol.stage4_active);
  CHECK(!pol.StepVdSwap(true, 0u, 4u, false));
  CHECK(!pol.ConsumeExitHoldForSwap(/*req_has_hud=*/true));

  // NC-C6-5: compare_mode=5 (Stage 4 HUD lockstep) enables native HUD; compare=3 keeps it off.
  CHECK(ShouldDrawNativeHud(/*compare=*/5u, false, 4u, false, false, true, true, true));
  CHECK(!ShouldDrawNativeHud(/*compare=*/3u, false, 4u, false, false, true, true, true));

  // NC-C6-1: Verify forzatech_bridge.cpp has ZERO hardcoded `total_laps = 3` fallback!
#if defined(COBALT_BRIDGE_CPP_PATH)
  std::ifstream ifs(COBALT_BRIDGE_CPP_PATH);
  CHECK(ifs.good());
  std::ostringstream ss;
  ss << ifs.rdbuf();
  const std::string src = ss.str();
  CHECK(src.find("total_laps = 3") == std::string::npos);
#endif
  return true;
}

// Wave R2-2: Live C321Component (0x82C37534, vtbl 0x820017C4) 3-2-1 / GO! countdown &
// high-contrast opponent/leader minimap blips + negative controls.
bool TestCountdown321AndMinimapBlipsWithNegativeControls() {
  FakeGuestMem mem;
  constexpr uint32_t kC321 = 0x35000000u;
  mem.WriteBeU32(kC321ComponentGlobal, kC321);
  mem.WriteBeU32(kC321, kC321ComponentVtable);
  mem.WriteU8(kC321 + kC321StartType, 3u);       // Standing 3-2-1 start
  mem.WriteBeF32(kC321 + kC321DurationS, 4.0f);  // 4.0s duration (sub_822E5E98)
  mem.WriteU8(kC321 + kC321FrozenFlag, 0u);
  mem.WriteU8(kC321 + kC321ActiveFlag, 1u);
  mem.WriteU8(kC321 + kC321FinishedFlag, 0u);

  auto rd32 = [&](uint32_t a, uint32_t& o) { return mem.ReadU32(a, o); };
  auto rd8 = [&](uint32_t a, uint8_t& o) { return mem.ReadU8(a, o); };
  auto rdf = [&](uint32_t a, float& o) { return mem.ReadF32(a, o); };

  Fm3CountdownState cd{};
  // elapsed=0.5s -> rem=3.5s (>3.0) -> hidden (0)
  mem.WriteBeF64(kC321 + kC321ElapsedS, 0.5);
  CHECK(ReadFm3CountdownState(kC321ComponentGlobal, 0.0, rd32, rd8, rdf, cd));
  CHECK(cd.valid && cd.countdown_digit == 0u);

  // elapsed=1.4s -> rem=2.6s -> digit "3"
  mem.WriteBeF64(kC321 + kC321ElapsedS, 1.4);
  CHECK(ReadFm3CountdownState(kC321ComponentGlobal, 0.0, rd32, rd8, rdf, cd));
  CHECK(cd.valid && cd.countdown_digit == 3u && Near(cd.remaining_s, 2.6));

  // elapsed=2.5s -> rem=1.5s -> digit "2"
  mem.WriteBeF64(kC321 + kC321ElapsedS, 2.5);
  CHECK(ReadFm3CountdownState(kC321ComponentGlobal, 0.0, rd32, rd8, rdf, cd));
  CHECK(cd.valid && cd.countdown_digit == 2u);

  // elapsed=3.6s -> rem=0.4s -> digit "1"
  mem.WriteBeF64(kC321 + kC321ElapsedS, 3.6);
  CHECK(ReadFm3CountdownState(kC321ComponentGlobal, 0.0, rd32, rd8, rdf, cd));
  CHECK(cd.valid && cd.countdown_digit == 1u);

  // finished=1, race_time=0.35s (<1.0s) -> "GO!" (digit 4)
  mem.WriteU8(kC321 + kC321FinishedFlag, 1u);
  CHECK(ReadFm3CountdownState(kC321ComponentGlobal, 0.35, rd32, rd8, rdf, cd));
  CHECK(cd.valid && cd.countdown_digit == 4u);

  // finished=1, race_time=1.25s (>=1.0s) -> hidden (0)
  CHECK(ReadFm3CountdownState(kC321ComponentGlobal, 1.25, rd32, rd8, rdf, cd));
  CHECK(cd.valid && cd.countdown_digit == 0u);

  // NC-R2-2a: Frozen pre-race intro (frozen_flag=1) MUST NOT show countdown digit!
  mem.WriteU8(kC321 + kC321FinishedFlag, 0u);
  mem.WriteU8(kC321 + kC321FrozenFlag, 1u);
  mem.WriteBeF64(kC321 + kC321ElapsedS, 2.5);
  CHECK(ReadFm3CountdownState(kC321ComponentGlobal, 0.0, rd32, rd8, rdf, cd));
  CHECK(cd.valid && cd.countdown_digit == 0u);

  // NC-R2-2b: Corrupt vtable MUST fail loudly!
  mem.WriteBeU32(kC321, 0xDEADBEEFu);
  CHECK(!ReadFm3CountdownState(kC321ComponentGlobal, 0.0, rd32, rd8, rdf, cd));

  // Minimap blips: 1 player + 2 AI (1 leader + 1 opponent) -> 2 blips with gold leader & red opponent.
  ShiftCarState cars[3]{};
  cars[0].stable_id = 0x1000u;
  cars[0].is_player = 1u;
  cars[0].position[0] = 10.0;
  cars[0].position[2] = 20.0;
  cars[1].stable_id = 0x2000u;
  cars[1].is_player = 0u;
  cars[1].position[0] = 30.0;
  cars[1].position[2] = 40.0;
  cars[2].stable_id = 0x3000u;
  cars[2].is_player = 0u;
  cars[2].position[0] = 50.0;
  cars[2].position[2] = 60.0;

  ShiftMinimapBlip blips[4]{};
  const uint32_t bc = BuildFm3MinimapBlips(cars, 3u, /*leader_car_addr=*/0x2000u, blips, 4u);
  CHECK(bc == 2u);
  CHECK(blips[0].kind == 2u && blips[0].color_rgba == kMinimapLeaderColorArgb &&
        Near(blips[0].world_x, 30.0) && Near(blips[0].world_z, 40.0));
  CHECK(blips[1].kind == 1u && blips[1].color_rgba == kMinimapOpponentColorArgb &&
        Near(blips[1].world_x, 50.0) && Near(blips[1].world_z, 60.0));
  return true;
}

}  // namespace

int main() {
  if (!TestEndConditionPositiveAndNC2()) return 1;
  if (!TestScoringStateAndNC3()) return 2;
  if (!TestTelemetryAndCircuitExt()) return 3;
  if (!TestStage4TransmittanceAndNC1_NC4_NC5()) return 4;
  if (!TestCountdown321AndMinimapBlipsWithNegativeControls()) return 5;
  std::printf("fm3_hud_c6_tests: PASS (5 suites + NC-C6-1..5 + NC-R2-2)\n");
  return 0;
}
