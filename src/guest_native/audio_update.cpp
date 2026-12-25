// FM3 deferred CAudioThread update throttling (ported from Pinyon/Lavender NR-1).
//
// Verified FM3 deferred audio command thunks:
// - sub_828E6B10: CCarAudioDeferred::Update (vt+28 -> sub_828EDB28, timed payload +4)
// - sub_828E6B70: CCarAudioDeferred::UndroppableUpdate (vt+32 -> sub_828E6938)
// - sub_8222C108: CAudioManagerDeferred::Update (vt+28 -> sub_8222F9B8, timed +4, flag +8)
// - sub_8222C1A0: CAudioManagerDeferred::UndroppableUpdate (vt+32 -> sub_8222CFA8)

#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/system/xmemory.h>

#include "guest_native/guest_native.h"
#include "native_renderer/forzatech_bridge/fm3_c8_promotion.h"

REXCVAR_DEFINE_UINT32(cobalt_audio_update_interval, 2, "Cobalt Shift",
                      "Run FM3's per-frame deferred audio updates on up to 1 frame in N "
                      "(keeping >= 30 Hz and carrying skipped dt; 1 = every frame)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_audio_update_mask, 0x1, "Cobalt Shift",
                      "Bitmask of deferred audio updates to throttle (0=car, 1=car2, 2=mgr, 3=mgr2; "
                      "default 0x1 throttles only droppable CCarAudioDeferred::Update while keeping "
                      "CAudioManagerDeferred::Update/FMOD EventSystem::update unthrottled at 1)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace cobalt::guest_native {
namespace {

uint8_t* Host(uint8_t* base, uint32_t address) {
  return base + address + rex::memory::detail::PhysicalHostOffset(address);
}
uint32_t Load32(uint8_t* base, uint32_t address) {
  uint32_t v;
  std::memcpy(&v, Host(base, address), 4);
  return std::byteswap(v);
}
float LoadF32(uint8_t* base, uint32_t address) {
  return std::bit_cast<float>(Load32(base, address));
}
void StoreF32(uint8_t* base, uint32_t address, float value) {
  const uint32_t bits = std::byteswap(std::bit_cast<uint32_t>(value));
  std::memcpy(Host(base, address), &bits, 4);
}

struct Command {
  uint32_t slot_offset;
  uint32_t target;
  bool timed;
  bool flagged;
};
constexpr std::array<Command, 4> kCommands = {{
    {28, 0x828EDB28u, true, false},
    {32, 0x828E6938u, false, false},
    {28, 0x8222F9B8u, true, true},
    {32, 0x8222CFA8u, false, false},
}};

struct Entry {
  uint32_t object = 0;
  uint32_t command = 0;
  uint32_t skipped = 0;
  float carried = 0.0f;
  uint8_t flag = 0;
};

constexpr size_t kMaxEntries = 64;
struct State {
  std::array<Entry, kMaxEntries> entries{};
  size_t count = 0;
  double drain_seconds = 0.0;
  std::chrono::steady_clock::time_point last_drain{};
};
State g_state;

uint32_t EffectiveInterval(uint32_t cmd_idx) {
  return cobalt::native_renderer::forzatech_bridge::fm3_c8_promotion::ComputeFm3AudioUpdateInterval(
      cmd_idx, IsNativeAudioEngineActive(), REXCVAR_GET(cobalt_audio_update_interval),
      g_state.drain_seconds);
}

template <uint32_t Idx>
bool ThrottleCommand(PPCContext& ctx, uint8_t* base) {
  if ((REXCVAR_GET(cobalt_audio_update_mask) & (1u << Idx)) == 0u) return false;
  const uint32_t payload = ctx.r4.u32;
  const uint32_t object = ctx.r3.u32;
  if (!object || !payload) return false;
  const uint32_t vtbl = Load32(base, object);
  if (!vtbl) return false;
  const Command& cmd = kCommands[Idx];
  if (Load32(base, vtbl + cmd.slot_offset) != cmd.target) return false;

  if constexpr (Idx == 2) {
    const auto now = std::chrono::steady_clock::now();
    if (g_state.last_drain.time_since_epoch().count() != 0) {
      const double dt = std::chrono::duration<double>(now - g_state.last_drain).count();
      if (dt > 0.0005 && dt < 0.25) {
        g_state.drain_seconds = (g_state.drain_seconds <= 0.0) ? dt : (g_state.drain_seconds * 0.9 + dt * 0.1);
      }
    }
    g_state.last_drain = now;
  }

  Entry* entry = nullptr;
  for (size_t i = 0; i < g_state.count; ++i) {
    if (g_state.entries[i].object == object && g_state.entries[i].command == Idx) {
      entry = &g_state.entries[i];
      break;
    }
  }
  if (!entry) {
    if (g_state.count >= kMaxEntries) return false;
    entry = &g_state.entries[g_state.count++];
    *entry = Entry{object, Idx, 0, 0.0f, 0};
  }

  const uint32_t interval = EffectiveInterval(Idx);
  const uint8_t cur_flag = cmd.flagged ? *Host(base, payload + 8) : 0u;
  const bool flag_changed = cmd.flagged && (cur_flag != entry->flag);
  const float dt = cmd.timed ? LoadF32(base, payload + 4) : 0.0f;

  if (!flag_changed && interval > 1 && entry->skipped + 1 < interval) {
    ++entry->skipped;
    if (cmd.timed) entry->carried += dt;
    return true;
  }
  if (cmd.timed && entry->carried > 0.0f) {
    StoreF32(base, payload + 4, dt + entry->carried);
  }
  entry->skipped = 0;
  entry->carried = 0.0f;
  entry->flag = cur_flag;
  return false;
}

bool AudioUpdateEnabled() {
  return REXCVAR_GET(cobalt_audio_update_interval) > 1 || IsNativeAudioEngineActive();
}

Replacement car_audio_update = {
    .name = "audio.car_update",
    .guest_address = 0x828E6B10u,
    .guest_code_size = 96,
    .guest_code_fnv1a = 0x03182632986CA3E0ull,
    .returns = kReturnNone,
    .enabled = AudioUpdateEnabled,
    .native = ThrottleCommand<0>,
    .written = nullptr,
};
Replacement car_audio_undrop = {
    .name = "audio.car_undroppable",
    .guest_address = 0x828E6B70u,
    .guest_code_size = 96,
    .guest_code_fnv1a = 0xB53A810FE3350BF9ull,
    .returns = kReturnNone,
    .enabled = AudioUpdateEnabled,
    .native = ThrottleCommand<1>,
    .written = nullptr,
};
Replacement mgr_audio_update = {
    .name = "audio.manager_update",
    .guest_address = 0x8222C108u,
    .guest_code_size = 24,
    .guest_code_fnv1a = 0xB3235A869FC0E9D8ull,
    .returns = kReturnNone,
    .enabled = AudioUpdateEnabled,
    .native = ThrottleCommand<2>,
    .written = nullptr,
};
Replacement mgr_audio_undrop = {
    .name = "audio.manager_undroppable",
    .guest_address = 0x8222C1A0u,
    .guest_code_size = 24,
    .guest_code_fnv1a = 0x4743638949F3D5E4ull,
    .returns = kReturnNone,
    .enabled = AudioUpdateEnabled,
    .native = ThrottleCommand<3>,
    .written = nullptr,
};

}  // namespace
}  // namespace cobalt::guest_native

COBALT_GUEST_NATIVE(828E6B10, ::cobalt::guest_native::car_audio_update)
COBALT_GUEST_NATIVE(828E6B70, ::cobalt::guest_native::car_audio_undrop)
COBALT_GUEST_NATIVE(8222C108, ::cobalt::guest_native::mgr_audio_update)
COBALT_GUEST_NATIVE(8222C1A0, ::cobalt::guest_native::mgr_audio_undrop)
