#include "native_renderer/forzatech_bridge/bridge_view_policy.h"
#include "native_renderer/resource_cache_budget.h"

#include <cstdio>
#include <cstdlib>

#define CHECK(cond)                                                                           \
  do {                                                                                        \
    if (!(cond)) {                                                                            \
      std::fprintf(stderr, "CHECK FAILED (%s:%d): %s\n", __FILE__, __LINE__, #cond);          \
      std::exit(1);                                                                           \
    }                                                                                         \
  } while (0)

namespace {

using cobalt::native_renderer::IsIdleFor;
using cobalt::native_renderer::NativeResourceCacheBudget;
using cobalt::native_renderer::forzatech_bridge::ShouldAllowNativeValid3d;
using cobalt::native_renderer::forzatech_bridge::ShouldCloseNativeFmv;
using cobalt::native_renderer::forzatech_bridge::ShouldDrawNativeHud;

void TestViewOwnershipPolicy() {
  // Active race driving with recent main world pass -> Native allowed.
  CHECK(ShouldAllowNativeValid3d(true, true, true, false, false, false, true, false, false, true,
                                 true, false));
  // Showroom, Pause, Rewind stay allowed even without recent main world pass.
  CHECK(ShouldAllowNativeValid3d(true, true, true, true, false, false, false, true, false, true,
                                 false, false));
  CHECK(ShouldAllowNativeValid3d(true, true, true, false, true, false, false, true, false, true,
                                 false, false));
  CHECK(ShouldAllowNativeValid3d(true, true, true, false, false, true, false, true, false, true,
                                 false, false));
  // Narrow view with active world pass and no host UI -> Native allowed.
  CHECK(ShouldAllowNativeValid3d(true, true, true, false, false, false, false, true, false, true,
                                 true, false));

  // Negative controls:
  // 1. World pass stopped (e.g. full-screen 2D menu / post-race UI) -> MUST yield to Xenos.
  CHECK(!ShouldAllowNativeValid3d(true, true, true, false, false, false, false, true, false, true,
                                  false, false));
  // 2. Stale game_view_active after world pass stopped -> MUST yield to Xenos.
  CHECK(!ShouldAllowNativeValid3d(true, true, true, false, false, false, true, false, false, true,
                                  false, false));
  // 3. Map active always yields even in showroom/pause.
  CHECK(!ShouldAllowNativeValid3d(true, true, true, true, true, true, true, false, false, true,
                                  true, true));
  // 4. Host UI open with narrow view and !game_view yields.
  CHECK(!ShouldAllowNativeValid3d(true, true, true, false, false, false, false, true, true, true,
                                  true, false));
  // 5. Missing camera or player or load not ready always yields.
  CHECK(!ShouldAllowNativeValid3d(false, true, true, false, false, false, true, false, false, false,
                                  false, false));
  CHECK(!ShouldAllowNativeValid3d(true, false, true, false, false, false, true, false, false, false,
                                  false, false));
  CHECK(!ShouldAllowNativeValid3d(true, true, false, false, false, false, true, false, false, false,
                                  false, false));
}

void TestHudOwnershipPolicy() {
  // Normal Stage 4 driving draws Native HUD when Xenos did not emit HUD.
  CHECK(ShouldDrawNativeHud(0u, false, 4u, true, false, true, false, true));
  // Stage 4 exit hold preserves HUD during 1-frame handback.
  CHECK(ShouldDrawNativeHud(0u, false, 4u, false, true, true, false, true));
  // F12 dual capture (compare=3, dual_capture_active=true, Stage 4) MUST draw Native HUD.
  CHECK(ShouldDrawNativeHud(3u, true, 4u, false, false, true, true, true));
  // compare=4/5 HUD lockstep always draw Native HUD when enabled.
  CHECK(ShouldDrawNativeHud(4u, false, 4u, false, false, false, true, true));
  CHECK(ShouldDrawNativeHud(5u, false, 4u, false, false, false, true, true));

  // Negative controls:
  // 1. CLI --compare=3 (dual_capture_active=false) stays 3D-only for parity suites.
  CHECK(!ShouldDrawNativeHud(3u, false, 4u, false, false, true, true, true));
  // 2. F12 dual capture under Stage 3 stays 3D-only.
  CHECK(!ShouldDrawNativeHud(3u, true, 3u, false, false, true, true, true));
  // 3. Non-driving or HUD disabled suppresses Native HUD.
  CHECK(!ShouldDrawNativeHud(3u, true, 4u, false, false, false, true, true));
  CHECK(!ShouldDrawNativeHud(3u, true, 4u, false, false, true, true, false));
  CHECK(!ShouldDrawNativeHud(5u, false, 4u, false, false, true, true, false));
  // 4. When Xenos already emitted HUD on compare=0, do not double-draw Native HUD.
  CHECK(!ShouldDrawNativeHud(0u, false, 4u, true, false, true, true, true));
}

void TestFmvTerminationPolicy() {
  CHECK(ShouldCloseNativeFmv(true, false, false, 1000u, 0u));
  CHECK(ShouldCloseNativeFmv(false, true, false, 1000u, 0u));
  CHECK(ShouldCloseNativeFmv(false, false, true, 500'000'000ull, 50'000'000ull));

  // Negative controls: active playback within poll timeout stays open.
  CHECK(!ShouldCloseNativeFmv(false, false, false, 500'000'000ull, 0u));
  CHECK(!ShouldCloseNativeFmv(false, false, true, 200'000'000ull, 100'000'000ull));
}

void TestResourceCacheBudget() {
  NativeResourceCacheBudget b{};
  b.maximum_live_bytes = 0;
  b.maximum_live_count = 100;
  b.maximum_state_count = 50;
  b.maximum_evictions_per_maintenance = 0;
  b.normal_idle_frames = 30;
  b.pressure_idle_frames = 90;
  b.Normalize();
  CHECK(b.maximum_live_bytes == 1u);
  CHECK(b.maximum_state_count == 100u);
  CHECK(b.maximum_evictions_per_maintenance == 1u);
  CHECK(b.pressure_idle_frames == 30u);

  CHECK(IsIdleFor(100u, 40u, 60u));
  // Negative control: not idle yet, or frame counter rewind.
  CHECK(!IsIdleFor(99u, 40u, 60u));
  CHECK(!IsIdleFor(39u, 40u, 1u));
}

}  // namespace

int main() {
  TestViewOwnershipPolicy();
  TestHudOwnershipPolicy();
  TestFmvTerminationPolicy();
  TestResourceCacheBudget();
  return 0;
}
