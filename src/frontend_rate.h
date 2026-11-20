// Cobalt Shift - Forza Motorsport 3 on ShiftGlue

#pragma once

// The player's frame limit (pinyon_shift_fh1_render_fps_limit: half the
// frame rate, 0 = the display's), apart from the front end's lower cap
// (src/frontend_rate.cpp).
namespace cobalt::frontend_rate {
int PlayerLimit();
// Takes effect at once: in a race, or in the front end up to its cap.
void SetPlayerLimit(int limit);
}  // namespace cobalt::frontend_rate
