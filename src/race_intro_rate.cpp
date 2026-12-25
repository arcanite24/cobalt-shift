// Cobalt Shift - Forza Motorsport 3 on ShiftGlue
//
// The pre-race intro (the flyover before the start) at the race's frame rate.
// FM3 asks for a present interval of 2 vblanks (half rate: 30 fps at the
// default cap) whenever the game object's mode (+360) is not 0, the race, or
// photo mode is on (+364). Two per-frame call sites pass that interval to
// the setter sub_821E1FA0 (this r3, interval r4), which hands it to the
// render thread (CRenderThread+2816, D3DRS_PRESENTINTERVAL): sub_8226E050
// (object r31) and sub_821F51C8 (object r19), both at the label just before
// the call, where r4 already holds 1 or 2. The race-start sequence
// (sub_822E6AD0) sets mode 2 for the intro and sub_822E5FE8 puts it back to
// 0 at GO; replays (4), mode 3 and photo mode keep the game's interval.
// The intro's clock and camera step by the frame time, so it keeps its
// length.

#include <atomic>
#include <cstdint>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "native_renderer/forzatech_bridge/forzatech_bridge.h"

REXCVAR_DEFINE_BOOL(cobalt_full_rate_race_intro, true, "Cobalt",
                    "Render the pre-race intro (the flyover before the start) at the race's "
                    "frame rate instead of half of it")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint32_t kModeOffset = 360;
constexpr uint32_t kRaceIntroMode = 2;
std::atomic<bool> g_logged{false};

void FullRateIntro(uint32_t object, PPCRegister& r4) {
  if (object) {
    cobalt::native_renderer::forzatech_bridge::ObserveRaceSession(object);
  }
  if (r4.u32 != 2 || !object || !REXCVAR_GET(cobalt_full_rate_race_intro)) return;
  auto* memory = rex::system::kernel_state()->memory();
  const uint32_t mode =
      rex::byte_swap(*memory->TranslateVirtual<const uint32_t*>(object + kModeOffset));
  if (mode != kRaceIntroMode) return;
  r4.u64 = 1;
  if (!g_logged.exchange(true, std::memory_order_relaxed)) {
    REXLOG_INFO("Race intro at the full frame rate (present interval 2 -> 1)");
  }
}
}  // namespace

// sub_8226E050, at 0x8226E1F0 (config/analysis/default.toml).
void CobaltRaceIntroRateA(PPCRegister& r31, PPCRegister& r4) { FullRateIntro(r31.u32, r4); }

// sub_821F51C8, at 0x821F5784.
void CobaltRaceIntroRateB(PPCRegister& r19, PPCRegister& r4) { FullRateIntro(r19.u32, r4); }
