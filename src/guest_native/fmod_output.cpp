// FM3 native audio & FMV PCM injection on FMOD Ex's XAudio1 render driver
// submitter (sub_821E5FA8).
//
// Unlike FH1/FH2 (XAudio2 41-voice graph), FM3's FMOD Ex 4.24 submits 256
// interleaved 6-channel float frames directly to XAudio1 via
// XAudioSubmitRenderDriverFrame inside sub_821E5FA8 (r31+24 = interleaved
// float[256*6], r31+32 = XAudio1 client handle). When Shift Engine's native
// audio engine or native FMV player is active, we smoothly crossfade and mix
// its 48 kHz stereo PCM directly into FMOD's 6-channel ring right before
// XAudioSubmitRenderDriverFrame.

#include "guest_native/guest_native.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>
#include <mutex>

#include <rex/cvar.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/system/xmemory.h>

REXCVAR_DEFINE_BOOL(cobalt_native_fmod_output, true, "Cobalt Shift",
                    "Allow native Shift Engine audio and FMV PCM injection into FM3 FMOD XAudio1 output")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace cobalt::guest_native {
namespace {

std::mutex g_audio_src_mutex;
NativeAudioPullFn g_fmv_fn = nullptr;
void* g_fmv_user = nullptr;
std::atomic<bool> g_fmv_active{false};

NativeAudioPullFn g_native_audio_fn = nullptr;
void* g_native_audio_user = nullptr;
std::atomic<bool> g_native_audio_active{false};

float g_native_mix_fade = 0.0f;

uint8_t* Host(uint8_t* base, uint32_t address) {
  return base + address + rex::memory::detail::PhysicalHostOffset(address);
}

uint32_t LoadU32(uint8_t* base, uint32_t address) {
  uint32_t v;
  std::memcpy(&v, Host(base, address), 4);
  return std::byteswap(v);
}

void StoreF32(uint8_t* base, uint32_t address, float f) {
  const uint32_t bits = std::byteswap(std::bit_cast<uint32_t>(f));
  std::memcpy(Host(base, address), &bits, 4);
}

float LoadF32(uint8_t* base, uint32_t address) {
  return std::bit_cast<float>(LoadU32(base, address));
}

// Intercepts sub_821E5FA8 before FMOD de-interleaves [r3+24] (256 frames x 6 ch).
// Note: we only inject into the interleaved buffer [r3+24] right before the
// original runs when native audio or native FMV is active, so XAudio1's wait
// and submit protocol stays 100% intact.
bool NativeFmodOutputInject(PPCContext& ctx, uint8_t* base) {
  const bool want_fmv = g_fmv_active.load(std::memory_order_acquire);
  const bool want_eng = g_native_audio_active.load(std::memory_order_acquire);
  if (!want_fmv && !want_eng && g_native_mix_fade <= 0.0001f) {
    return false;
  }
  const uint32_t obj = ctx.r3.u32;
  if (!obj) return false;
  const uint32_t buf_addr = LoadU32(base, obj + 24);
  if (buf_addr < 0x00010000u || buf_addr >= 0xE0000000u) return false;

  constexpr int kFrames = 256;
  std::array<float, kFrames * 2> eng_pcm{};
  std::array<float, kFrames * 2> fmv_pcm{};
  bool has_eng = false;
  bool has_fmv = false;
  {
    std::lock_guard lock(g_audio_src_mutex);
    if (want_eng && g_native_audio_fn) {
      has_eng = g_native_audio_fn(g_native_audio_user, eng_pcm.data(), kFrames) > 0;
    }
    if (want_fmv && g_fmv_fn) {
      has_fmv = g_fmv_fn(g_fmv_user, fmv_pcm.data(), kFrames) > 0;
    }
  }
  const float target_fade = (has_eng || has_fmv) ? 1.0f : 0.0f;
  const float step = (target_fade > g_native_mix_fade) ? (1.0f / 512.0f) : (-1.0f / 512.0f);
  for (int i = 0; i < kFrames; ++i) {
    g_native_mix_fade = std::clamp(g_native_mix_fade + step, 0.0f, 1.0f);
    const float w = g_native_mix_fade;
    const float keep = 1.0f - w;
    const uint32_t frame_base = buf_addr + uint32_t(i) * 24u;
    const float in_l = (has_fmv ? fmv_pcm[i * 2] : 0.0f) + (has_eng && !has_fmv ? eng_pcm[i * 2] : 0.0f);
    const float in_r = (has_fmv ? fmv_pcm[i * 2 + 1] : 0.0f) + (has_eng && !has_fmv ? eng_pcm[i * 2 + 1] : 0.0f);
    const float gl = LoadF32(base, frame_base + 0);
    const float gr = LoadF32(base, frame_base + 4);
    StoreF32(base, frame_base + 0, gl * keep + in_l * w);
    StoreF32(base, frame_base + 4, gr * keep + in_r * w);
    // Attenuate center/LFE/surround guest channels smoothly while native stereo owns output.
    for (uint32_t ch = 2; ch < 6; ++ch) {
      const float gc = LoadF32(base, frame_base + ch * 4u);
      StoreF32(base, frame_base + ch * 4u, gc * keep);
    }
  }
  return false;  // Let the original de-interleave and submit to XAudio1.
}

bool FmodOutputEnabled() { return REXCVAR_GET(cobalt_native_fmod_output); }

Replacement fmod_xaudio1_submit = {
    .name = "fmod.xaudio1_submit",
    .guest_address = 0x821E5FA8u,
    .guest_code_size = 236,
    .guest_code_fnv1a = 0x2F6AAE705192A667ull,
    .returns = kReturnNone,
    .enabled = FmodOutputEnabled,
    .native = NativeFmodOutputInject,
    .written = nullptr,
};

}  // namespace

void SetNativeFmvAudioSource(NativeAudioPullFn fn, void* user) {
  std::lock_guard lock(g_audio_src_mutex);
  g_fmv_fn = fn;
  g_fmv_user = user;
  g_fmv_active.store(fn != nullptr, std::memory_order_release);
}

bool IsNativeFmvAudioActive() { return g_fmv_active.load(std::memory_order_acquire); }

void SetNativeAudioEngineSource(NativeAudioPullFn fn, void* user) {
  std::lock_guard lock(g_audio_src_mutex);
  g_native_audio_fn = fn;
  g_native_audio_user = user;
  g_native_audio_active.store(fn != nullptr, std::memory_order_release);
}

bool IsNativeAudioEngineActive() { return g_native_audio_active.load(std::memory_order_acquire); }

int32_t GetGuestRadioStation(int32_t* out_off_index) {
  if (out_off_index) *out_off_index = 0;
  return -1;
}

bool IsGuestVoPassthroughActive() { return false; }

}  // namespace cobalt::guest_native

COBALT_GUEST_NATIVE(821E5FA8, ::cobalt::guest_native::fmod_xaudio1_submit)
