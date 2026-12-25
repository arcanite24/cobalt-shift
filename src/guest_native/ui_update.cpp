// FM3 CUserInterface4::Update (sub_82703C18) & CCustomRendererCtrl::Submit (sub_8242A2C0)
// throttling & Stage 4 Native HUD bypass, ported from Pinyon/Lavender Shift.

#include <array>
#include <cstdint>

#include <rex/cvar.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>

#include "guest_native/guest_native.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"

REXCVAR_DEFINE_UINT32(cobalt_ui_update_interval, 1, "Cobalt Shift",
                      "Run CUserInterface4::Update on 1 frame in N, carrying skipped dt "
                      "(1 = every frame)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

extern "C" REX_FUNC(__imp__sub_8242A2C0);

namespace cobalt::guest_native {
namespace {

uint32_t Interval() { return REXCVAR_GET(cobalt_ui_update_interval); }

bool Enabled() {
  return Interval() > 1 || cobalt::native_renderer::forzatech_bridge::IsNativeFullBypassActive();
}

constexpr size_t kMaxControls = 16;
struct State {
  uint32_t ui_object = 0;
  uint32_t skipped = 0;
  double carried = 0.0;
  std::array<uint32_t, kMaxControls> controls{};
  size_t control_count = 0;
  std::array<uint32_t, kMaxControls> recording{};
  size_t recording_count = 0;
  bool recording_open = false;
};
State state;

void CloseRecording() {
  if (!state.recording_open) return;
  state.recording_open = false;
  state.controls = state.recording;
  state.control_count = state.recording_count;
}

bool UiUpdateNative(PPCContext& ctx, uint8_t* base) {
  const bool stage4_hud = cobalt::native_renderer::forzatech_bridge::IsNativeFullBypassActive();
  if (Interval() <= 1 && !stage4_hud) return false;
  CloseRecording();
  if (ctx.r3.u32 != state.ui_object) {
    state = State{};
    state.ui_object = ctx.r3.u32;
  }
  const double dt = ctx.f1.f64;
  bool should_skip = false;
  if (stage4_hud && dt > 0.0 && dt < 0.05) {
    should_skip = (state.carried + dt) < 0.048 && state.skipped < 6;
  } else if (state.control_count != 0 && state.skipped + 1 < Interval()) {
    should_skip = true;
  }
  if (should_skip) {
    ++state.skipped;
    state.carried += dt;
    if (!stage4_hud) {
      for (size_t i = 0; i < state.control_count; ++i) {
        PPCContext call = ctx;
        call.r3.u64 = state.controls[i];
        __imp__sub_8242A2C0(call, base);
      }
    }
    return true;
  }
  ctx.f1.f64 += state.carried;
  state.skipped = 0;
  state.carried = 0.0;
  state.recording_count = 0;
  state.recording_open = true;
  return false;
}

bool CustomRendererNative(PPCContext& ctx, uint8_t* /*base*/) {
  if (state.recording_open && state.recording_count < kMaxControls) {
    const uint32_t control = ctx.r3.u32;
    bool seen = false;
    for (size_t i = 0; i < state.recording_count; ++i) seen |= state.recording[i] == control;
    if (!seen) state.recording[state.recording_count++] = control;
  }
  if (cobalt::native_renderer::forzatech_bridge::IsNativeFullBypassActive()) {
    return true;
  }
  return false;
}

Replacement ui_update_replacement = {
    .name = "ui.update_interval",
    .guest_address = 0x82703C18u,
    .guest_code_size = 336,
    .guest_code_fnv1a = 0x02C78ADB3006938Eull,
    .returns = kReturnNone,
    .enabled = Enabled,
    .native = UiUpdateNative,
    .written = nullptr,
};

Replacement custom_renderer_replacement = {
    .name = "ui.custom_renderer_submit",
    .guest_address = 0x8242A2C0u,
    .guest_code_size = 120,
    .guest_code_fnv1a = 0x145669114F9ED07Full,
    .returns = kReturnNone,
    .enabled = Enabled,
    .native = CustomRendererNative,
    .written = nullptr,
};

}  // namespace
}  // namespace cobalt::guest_native

COBALT_GUEST_NATIVE(82703C18, ::cobalt::guest_native::ui_update_replacement)
COBALT_GUEST_NATIVE(8242A2C0, ::cobalt::guest_native::custom_renderer_replacement)
