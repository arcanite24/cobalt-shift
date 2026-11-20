// Cobalt Shift - Forza Motorsport 3 on ShiftGlue
//
// Faster screen transitions on the way into a race. File reads take ~70 ms
// of a race load; the waits are the front end's own animations.
//
// Pre-race START RACE: the race start sequence (sub_822E6AD0, overridden in
// frozen_grid.cpp) fades the pre-race cameras out over the float at
// 0x82C37570 (Media\GameTunableSettings\321Tuning.xml, PreRaceCamsFadeOut
// Duration 1.0; HoldDuration 0.0 at +4) and only then calls the loader
// sub_822E69E0: one second of nothing. At 0 the game takes its "fade done"
// branch at once (duration minus hold is not above the clock, so no divide).
//
// Event screen START RACE: about 1.5 s pass between the press (the profile
// save) and the loading screen's sequence, at full frame rate with no I/O:
// the UI's exit and entry animations, timed by the UI's own clock (they keep
// running with the main loop's dt at 0), which reads guest time. The
// CLoading screen (vtable 0x8201CF84) enters at sub_82380598 and builds the
// loading sequence in sub_823800F0 (slot 30, after the UI event in slot 16,
// sub_8237F960); between the two, guest time runs cobalt_transition_speed
// times faster (rex::chrono::Clock::set_guest_time_scalar), with a host-time
// limit in case the loading sequence never comes.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>

#include <rex/chrono/clock.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>

REXCVAR_DEFINE_BOOL(cobalt_fast_transitions, true, "Cobalt",
                    "Cut the front end's transition waits on the way into a race (the "
                    "pre-race camera fade, the event screen's exit animation)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(cobalt_transition_speed, 6.0, "Cobalt",
                      "How many times faster guest time runs during the event screen's "
                      "transition into the loading screen")
    .range(1.0, 20.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
using Clock = std::chrono::steady_clock;
constexpr uint32_t kPreRaceFadeOut = 0x82C37570;
constexpr auto kWindowLimit = std::chrono::milliseconds(2500);

std::atomic<bool> g_window{false};
std::atomic<int64_t> g_window_start{0};
std::atomic<int64_t> g_last_enter{0};

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
      .count();
}

void EndWindow(const char* why) {
  if (!g_window.exchange(false)) return;
  rex::chrono::Clock::set_guest_time_scalar(1.0);
  REXLOG_INFO("Transition speed-up ended after {} ms ({})", NowMs() - g_window_start.load(), why);
}
}  // namespace

namespace cobalt::transitions {

// Before each race start sequence update.
void BeforeRaceStart(uint8_t* base) {
  if (!REXCVAR_GET(cobalt_fast_transitions)) return;
  std::memset(base + kPreRaceFadeOut, 0, 4);  // 0.0f
}

// Once a main-loop frame.
void Tick() {
  if (g_window.load(std::memory_order_relaxed) &&
      NowMs() - g_window_start.load() > kWindowLimit.count()) {
    EndWindow("time limit");
  }
}

}  // namespace cobalt::transitions

// CLoading's entry (sub_82380598, first instruction).
void CobaltLoadingEnter(PPCRegister& r3) {
  const int64_t now = NowMs();
  const int64_t last = g_last_enter.exchange(now);
  if (now - last < 500) return;  // repeated calls: not a new screen
  REXLOG_INFO("CLoading enter {:08X}", r3.u32);
  if (!REXCVAR_GET(cobalt_fast_transitions) || g_window.exchange(true)) return;
  const double speed = REXCVAR_GET(cobalt_transition_speed);
  g_window_start.store(now);
  rex::chrono::Clock::set_guest_time_scalar(speed);
  REXLOG_INFO("Transition speed-up: guest time x{:.1f}", speed);
}

// CLoading's UI event handler (sub_8237F960, r4 the event).
void CobaltLoadingEvent(PPCRegister& r4) {
  REXLOG_INFO("CLoading event {:08X}", r4.u32);
}

// The loading sequence's builder (sub_823800F0, first instruction).
void CobaltLoadingSequence(PPCRegister& r3) {
  REXLOG_INFO("CLoading sequence {:08X}", r3.u32);
  EndWindow("loading screen");
}
