// Cobalt Shift - front-end frame rate (#21, CB-35)
//
// FM3's menu animations advance by at least 1/120 s per rendered frame,
// whatever the frame time, so above 120 fps the front end runs cap/120 times
// too fast (FM3-ReGPU session 40, MIT, src/hooks/frontend_rate.cpp: 19 frames
// for the Free Play submenu at 60 fps, ~40 at 120, 240 and 360). Its fix:
// the front end renders at most 120 fps, races at the full cap. The tiling
// set-up, sub_82798890, runs when the renderer switches scenario: index 0
// (+0 of r3) is the front end (photo mode too), 1 the race.
//
// Cobalt's frame rate is pinyon_shift_fh1_render_fps_limit, which the SDK
// reads every vblank tick (two guest vblanks per rendered frame at FH1's
// pacing, one FM3 frame per vblank: limit 30 = 60 fps). Under the default 60
// fps cap nothing changes. The player's own limit is kept apart from the one
// in force, so the F6 menu's FRAME RATE (SetPlayerLimit) holds across front
// end and race; a limit read once at the first scenario put the race back at
// the start's cap.

#include <atomic>
#include <string>

#include <rex/types.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>

#include "frontend_rate.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>

REXCVAR_DEFINE_INT32(cobalt_frontend_fps, 120, "Cobalt",
                     "Most frames a second FM3's front end (menus, photo mode) renders when "
                     "the frame cap is higher: its menus animate per frame and run too fast "
                     "above 120. 0: the front end runs at the full cap")
    .range(0, 1000);

extern "C" REX_FUNC(__imp__sub_82798890);

namespace {
// The player's limit (the settings file's or the command line's, then the
// F6 menu's), apart from the one in force: the front end lowers the latter.
std::atomic<int> g_player_limit{-1};
// The scenario in force: -1 before the first, 0 the front end, 1 a race.
std::atomic<int> g_scenario{-1};

int PlayerLimitNow() {
  int limit = g_player_limit.load();
  if (limit < 0) {
    limit = std::atoi(rex::cvar::GetFlagByName("pinyon_shift_fh1_render_fps_limit").c_str());
    int expected = -1;
    if (!g_player_limit.compare_exchange_strong(expected, limit)) limit = expected;
  }
  return limit;
}

// Sets the limit for the scenario in force.
void Apply(const char* why) {
  const int user_limit = PlayerLimitNow();
  const int frontend_fps = REXCVAR_GET(cobalt_frontend_fps);
  const int frontend_limit = std::max(15, frontend_fps / 2);
  const bool capped = g_scenario.load() == 0 && frontend_fps > 0 &&
                      (user_limit <= 0 || user_limit > frontend_limit);
  const int limit = capped ? frontend_limit : user_limit;
  if (rex::cvar::GetFlagByName("pinyon_shift_fh1_render_fps_limit") == std::to_string(limit)) {
    return;
  }
  rex::cvar::SetFlagByName("pinyon_shift_fh1_render_fps_limit", std::to_string(limit));
  REXLOG_INFO("Frame limit {} fps ({}; cap {})", limit * 2, why,
              user_limit > 0 ? std::to_string(user_limit * 2) + " fps" : std::string("display"));
}
}  // namespace

namespace cobalt::frontend_rate {
int PlayerLimit() { return PlayerLimitNow(); }
void SetPlayerLimit(int limit) {
  g_player_limit.store(limit);
  Apply("settings");
}
}  // namespace cobalt::frontend_rate

extern "C" REX_FUNC(sub_82798890) {
  const uint32_t object = ctx.r3.u32;
  __imp__sub_82798890(ctx, base);
  // The renderer is a heap object: no physical-range offset.
  const uint32_t index = rex::byte_swap(*reinterpret_cast<const uint32_t*>(base + object));
  g_scenario.store(index == 0 ? 0 : 1);
  Apply(index == 0 ? "front end" : "race");
}
