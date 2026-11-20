// Cobalt Shift - Forza Motorsport 3 on ShiftGlue
//
// Skips the pre-race intro: the camera shots of the player's car before the
// countdown. Press A while it plays, or set cobalt_skip_race_intro to skip
// it every race.
//
// The race start sequence (sub_822E6AD0, frozen_grid.cpp) restarts its clock
// at 0 when the intro starts; "3" shows at about 6.7 s, GO at 9.5. The
// intro's shot cameras, the countdown beeps and the release of the player's
// camera all step by the main loop's frame time, so the skip fast-forwards
// that (sub_821F6AF8 returning dt with r3 1, as the frozen grid does with 0)
// until the clock reaches kTarget, just before "3": every event still fires
// in order, and the countdown and GO play at normal speed. The cars sit on
// the grid until GO, so the larger steps move nothing.

#include "race_intro_skip.h"

#include <algorithm>
#include <atomic>

#include <rex/cvar.h>
#include <rex/input/input_system.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(cobalt_skip_race_intro, false, "Cobalt",
                    "Skip the pre-race intro (the camera shots of your car before the "
                    "countdown) every race; otherwise A skips it while it plays")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
// Just before the countdown's "3" (about 6.7 s).
constexpr double kTarget = 6.2;
// Frame time while skipping: 6 s of intro in about 120 frames.
constexpr double kStep = 0.05;
// Ignore A for this long after the intro starts: it is the button that
// started the race.
constexpr double kArmAfter = 0.3;

rex::input::InputSystem* g_input = nullptr;
std::atomic<bool> g_playing{false};
std::atomic<double> g_clock{0.0};
std::atomic<bool> g_skipping{false};
bool g_a_was_down = true;

bool ADown() {
  if (!g_input) return false;
  rex::input::X_INPUT_STATE state = {};
  using rex::X_RESULT;
  if (g_input->GetState(0, &state) != X_ERROR_SUCCESS) return false;
  return (uint16_t(state.gamepad.buttons) & 0x1000) != 0;  // XINPUT_GAMEPAD_A
}
}  // namespace

namespace cobalt::race_intro {

void SetInput(rex::input::InputSystem* input) { g_input = input; }

void OnSequence(bool playing, double clock) {
  const bool was_playing = g_playing.exchange(playing, std::memory_order_relaxed);
  g_clock.store(clock, std::memory_order_relaxed);
  if (!playing || clock >= kTarget) {
    if (g_skipping.exchange(false, std::memory_order_relaxed)) {
      REXLOG_INFO("Race intro skipped to {:.2f} s of the start clock", clock);
    }
    g_a_was_down = true;
    return;
  }
  if (!was_playing) g_a_was_down = true;
  const bool a_down = ADown();
  const bool pressed = a_down && !g_a_was_down && clock >= kArmAfter;
  g_a_was_down = a_down;
  if (!g_skipping.load(std::memory_order_relaxed) &&
      (pressed || REXCVAR_GET(cobalt_skip_race_intro))) {
    g_skipping.store(true, std::memory_order_relaxed);
    REXLOG_INFO("Skipping the race intro at {:.2f} s ({})", clock,
                pressed ? "A" : "cobalt_skip_race_intro");
  }
}

bool FastForward(double& dt) {
  if (!g_skipping.load(std::memory_order_relaxed) || !g_playing.load(std::memory_order_relaxed)) {
    return false;
  }
  const double left = kTarget - g_clock.load(std::memory_order_relaxed);
  if (left <= 0.0) return false;
  dt = std::clamp(left, 0.001, kStep);
  return true;
}

}  // namespace cobalt::race_intro
