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
#include "diagnostics.h"
#include "diagnostics/session_recorder.h"
#include "native_audio/fm3_audio_c7.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/system/xmemory.h>

REXCVAR_DEFINE_BOOL(cobalt_native_fmod_output, true, "Cobalt Shift",
                    "Allow native Shift Engine audio and FMV PCM injection into FM3 FMOD XAudio1 output")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(
    cobalt_audio_dump_wav, "", "Cobalt Shift",
    "Optional output path to dump 48 kHz 16-bit stereo post-mix WAV & log audio sanity metrics")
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
std::atomic<bool> g_guest_vo_passthrough{false};
std::atomic<bool> g_guest_vo_speech_active{false};

float g_native_mix_fade = 0.0f;
cobalt::native_audio::fm3_audio_c7::Fm3IsolatedVoEnergyTracker g_vo_energy_tracker{};

std::mutex g_wav_mutex;
std::ofstream g_wav_file;
std::string g_wav_path;
uint32_t g_wav_data_bytes = 0u;
bool g_wav_finalized = false;
std::atomic<bool> g_wav_armed{true};
std::atomic<uint64_t> g_wav_discarded_blocks{0u};
std::atomic<uint64_t> g_wav_expected_frames{0u};
std::chrono::steady_clock::time_point g_wav_last_block_tp{};
uint64_t g_wav_max_block_gap_us = 0u;
uint64_t g_wav_stall_gaps_gt50ms = 0u;
std::atomic<bool> g_fmod_last_block_native{false};
std::atomic<bool> g_xenos_tap_enabled{false};
std::mutex g_xenos_tap_init_mutex;
std::atomic<cobalt::diagnostics::LockFreeStereoPcmRing*> g_xenos_tap_ring{nullptr};
std::unique_ptr<cobalt::diagnostics::LockFreeStereoPcmRing> g_xenos_tap_storage;
cobalt::native_audio::fm3_audio_c7::Fm3AudioSanityAccumulator g_audio_sanity{};

void WriteLe16(uint8_t* dst, uint16_t v) {
  dst[0] = static_cast<uint8_t>(v & 0xFFu);
  dst[1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
}

void WriteLe32(uint8_t* dst, uint32_t v) {
  dst[0] = static_cast<uint8_t>(v & 0xFFu);
  dst[1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
  dst[2] = static_cast<uint8_t>((v >> 16u) & 0xFFu);
  dst[3] = static_cast<uint8_t>((v >> 24u) & 0xFFu);
}

void WriteWavHeader(std::ofstream& ofs, uint32_t data_bytes) {
  uint8_t hdr[44]{};
  std::memcpy(hdr + 0, "RIFF", 4);
  WriteLe32(hdr + 4, 36u + data_bytes);
  std::memcpy(hdr + 8, "WAVE", 4);
  std::memcpy(hdr + 12, "fmt ", 4);
  WriteLe32(hdr + 16, 16u);
  WriteLe16(hdr + 20, 1u);       // PCM
  WriteLe16(hdr + 22, 2u);       // Stereo
  WriteLe32(hdr + 24, 48000u);   // 48 kHz
  WriteLe32(hdr + 28, 48000u * 4u);
  WriteLe16(hdr + 32, 4u);       // Block align
  WriteLe16(hdr + 34, 16u);      // 16-bit
  std::memcpy(hdr + 36, "data", 4);
  WriteLe32(hdr + 40, data_bytes);
  ofs.seekp(0, std::ios::beg);
  ofs.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
}

void CloseWavDumpLocked() {
  if (!g_wav_file.is_open()) return;
  WriteWavHeader(g_wav_file, g_wav_data_bytes);
  g_wav_file.flush();
  g_wav_file.close();
  const auto sum = g_audio_sanity.Summarize();
  const uint64_t expected_frames = g_wav_expected_frames.load(std::memory_order_acquire);
  const int64_t dur_delta_ms = cobalt::native_audio::fm3_audio_c7::ComputeAudioDumpDurationDeltaMs(
      sum.total_frames, expected_frames, 48000u);
  const bool dur_aligned = cobalt::native_audio::fm3_audio_c7::IsAudioDumpAligned(
      sum.total_frames, expected_frames, 48000u, 50u);
  const double max_gap_ms = static_cast<double>(g_wav_max_block_gap_us) / 1000.0;
  REXLOG_INFO(
      "Cobalt audio WAV dump finalized '{}': frames={} expected={} delta_ms={} aligned={} "
      "max_gap_ms={:.2f} stall_gaps={} rms={:.2f}dBFS peak={:.2f}dBFS "
      "approx_lufs={:.2f} clipped={} ({:.4f}%) native_blks={} vo_blks={} discarded_blks={} sane={}",
      g_wav_path, static_cast<unsigned long long>(sum.total_frames),
      static_cast<unsigned long long>(expected_frames), static_cast<long long>(dur_delta_ms),
      dur_aligned ? "1" : "0", max_gap_ms, static_cast<unsigned long long>(g_wav_stall_gaps_gt50ms),
      sum.rms_dbfs, sum.peak_dbfs, sum.approx_lufs,
      static_cast<unsigned long long>(sum.clipped_samples), sum.clipped_ratio * 100.0f,
      static_cast<unsigned long long>(sum.native_active_blocks),
      static_cast<unsigned long long>(sum.guest_vo_blocks),
      static_cast<unsigned long long>(g_wav_discarded_blocks.load(std::memory_order_relaxed)),
      sum.sane ? "PASS" : "FAIL");
  diagnostics::RecordEvent(
      "audio.sanity_summary",
      {{"wav_path", g_wav_path},
       {"total_frames", std::to_string(sum.total_frames)},
       {"expected_frames", std::to_string(expected_frames)},
       {"duration_delta_ms", std::to_string(dur_delta_ms)},
       {"duration_aligned", dur_aligned ? "1" : "0"},
       {"max_block_gap_ms", std::to_string(max_gap_ms)},
       {"stall_gaps_gt50ms", std::to_string(g_wav_stall_gaps_gt50ms)},
       {"rms_dbfs", std::to_string(sum.rms_dbfs)},
       {"peak_dbfs", std::to_string(sum.peak_dbfs)},
       {"approx_lufs", std::to_string(sum.approx_lufs)},
       {"clipped_samples", std::to_string(sum.clipped_samples)},
       {"native_active_blocks", std::to_string(sum.native_active_blocks)},
       {"guest_vo_blocks", std::to_string(sum.guest_vo_blocks)},
       {"discarded_blocks",
        std::to_string(g_wav_discarded_blocks.load(std::memory_order_relaxed))},
       {"sane", sum.sane ? "1" : "0"}});
  g_wav_path.clear();
  g_wav_data_bytes = 0u;
  g_wav_last_block_tp = {};
  g_wav_max_block_gap_us = 0u;
  g_wav_stall_gaps_gt50ms = 0u;
  g_audio_sanity.Reset();
}

void RecordPostMixStereoIfDumping(const float* post_lr, uint32_t frames, bool native_active,
                                  bool vo_active) {
  const std::string want_path = REXCVAR_GET(cobalt_audio_dump_wav);
  if (want_path.empty()) {
    std::lock_guard lock(g_wav_mutex);
    if (g_wav_file.is_open()) CloseWavDumpLocked();
    return;
  }
  std::lock_guard lock(g_wav_mutex);
  if (!cobalt::native_audio::fm3_audio_c7::ShouldWriteAudioDumpBlock(
          /*want_wav=*/true, g_wav_armed.load(std::memory_order_acquire), g_wav_finalized)) {
    return;
  }
  if (want_path != g_wav_path) {
    CloseWavDumpLocked();
    std::error_code ec;
    const auto p = std::filesystem::path(want_path);
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
    g_wav_file.open(p, std::ios::binary | std::ios::trunc);
    if (!g_wav_file.is_open()) return;
    g_wav_path = want_path;
    g_wav_data_bytes = 0u;
    g_audio_sanity.Reset();
    WriteWavHeader(g_wav_file, 0u);
  }
  if (!g_wav_file.is_open()) return;
  const auto blk_now = std::chrono::steady_clock::now();
  if (g_wav_last_block_tp != std::chrono::steady_clock::time_point{}) {
    const uint64_t gap_us = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(blk_now - g_wav_last_block_tp)
            .count());
    if (gap_us > g_wav_max_block_gap_us) g_wav_max_block_gap_us = gap_us;
    if (gap_us > 50000u) ++g_wav_stall_gaps_gt50ms;
  }
  g_wav_last_block_tp = blk_now;
  g_audio_sanity.ObserveStereoBlock(post_lr, frames, native_active, vo_active);
  std::array<int16_t, 512> pcm16{};
  const uint32_t count = std::min<uint32_t>(frames * 2u, static_cast<uint32_t>(pcm16.size()));
  for (uint32_t i = 0u; i < count; ++i) {
    const float v = std::isfinite(post_lr[i]) ? std::clamp(post_lr[i], -1.0f, 1.0f) : 0.0f;
    pcm16[i] = static_cast<int16_t>(std::lrintf(v * 32767.0f));
  }
  const uint32_t bytes = count * sizeof(int16_t);
  g_wav_file.write(reinterpret_cast<const char*>(pcm16.data()), bytes);
  g_wav_data_bytes += bytes;
}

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
  const bool want_wav = !REXCVAR_GET(cobalt_audio_dump_wav).empty();
  const bool want_tap = g_xenos_tap_enabled.load(std::memory_order_acquire);
  if (!want_fmv && !want_eng && g_native_mix_fade <= 0.0001f && !want_wav && !want_tap) {
    g_fmod_last_block_native.store(false, std::memory_order_release);
    g_vo_energy_tracker.Reset();
    g_guest_vo_speech_active.store(false, std::memory_order_release);
    return false;
  }
  const uint32_t obj = ctx.r3.u32;
  if (!obj) return false;
  const uint32_t buf_addr = LoadU32(base, obj + 24);
  if (buf_addr < 0x00010000u || buf_addr >= 0xE0000000u) return false;

  constexpr int kFrames = 256;
  std::array<float, kFrames * 2> eng_pcm{};
  std::array<float, kFrames * 2> fmv_pcm{};
  std::array<float, kFrames * 6> pre_guest_6ch{};
  std::array<float, kFrames * 2> post_mix_lr{};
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
  // Slice C7: When native driving audio is active without the shadow Xenos tap,
  // FM3 guest driving/music categories (+0x400..+0x42C on CAudioEngine) are
  // selectively zeroed while UI4/3-2-1/Rewind/VO stay at 100%, so we mix
  // additively. When the session-recorder Xenos tap is enabled, guest FMOD runs
  // unmuted in shadow mode, so we replace speaker output with pure Native PCM
  // while tapping full-mix pre_guest_6ch FL/FR into the 10 s ringbuffer.
  const bool replace_guest_all = has_fmv || (want_tap && has_eng);
  const bool do_inject = want_fmv || want_eng || (g_native_mix_fade > 0.0001f);
  for (int i = 0; i < kFrames; ++i) {
    const uint32_t frame_base = buf_addr + uint32_t(i) * 24u;
    float g[6]{};
    for (uint32_t ch = 0; ch < 6; ++ch) {
      g[ch] = LoadF32(base, frame_base + ch * 4u);
      pre_guest_6ch[uint32_t(i) * 6u + ch] = g[ch];
    }
    if (do_inject) {
      g_native_mix_fade = std::clamp(g_native_mix_fade + step, 0.0f, 1.0f);
      const float w = g_native_mix_fade;
      const float in_l =
          (has_fmv ? fmv_pcm[i * 2] : 0.0f) + (has_eng && !has_fmv ? eng_pcm[i * 2] : 0.0f);
      const float in_r =
          (has_fmv ? fmv_pcm[i * 2 + 1] : 0.0f) + (has_eng && !has_fmv ? eng_pcm[i * 2 + 1] : 0.0f);
      cobalt::native_audio::fm3_audio_c7::MixNativeStereoInto6ChFrame(g, in_l, in_r, w,
                                                                      replace_guest_all);
      for (uint32_t ch = 0; ch < 6; ++ch) {
        StoreF32(base, frame_base + ch * 4u, g[ch]);
      }
    }
    post_mix_lr[uint32_t(i) * 2u] = g[0];
    post_mix_lr[uint32_t(i) * 2u + 1u] = g[1];
  }

  const bool vo_passthrough =
      g_guest_vo_passthrough.load(std::memory_order_acquire) && has_eng && !has_fmv;
  const bool vo_speech =
      g_vo_energy_tracker.ObservePreMix6ChBlock(pre_guest_6ch.data(), kFrames, vo_passthrough);
  g_guest_vo_speech_active.store(vo_speech, std::memory_order_release);

  g_fmod_last_block_native.store(has_eng || has_fmv, std::memory_order_release);

  if (want_tap) {
    if (auto* ring = g_xenos_tap_ring.load(std::memory_order_acquire)) {
      std::array<float, kFrames * 2> guest_lr{};
      for (int i = 0; i < kFrames; ++i) {
        guest_lr[size_t(i) * 2u + 0u] = pre_guest_6ch[size_t(i) * 6u + 0u];
        guest_lr[size_t(i) * 2u + 1u] = pre_guest_6ch[size_t(i) * 6u + 1u];
      }
      ring->Push(guest_lr.data(), kFrames);
    }
  }

  if (want_wav) {
    if (g_wav_armed.load(std::memory_order_acquire)) {
      RecordPostMixStereoIfDumping(post_mix_lr.data(), kFrames, has_eng || has_fmv, vo_speech);
    } else {
      g_wav_discarded_blocks.fetch_add(1u, std::memory_order_relaxed);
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

void SetGuestVoPassthroughActive(bool active) {
  g_guest_vo_passthrough.store(active, std::memory_order_release);
  if (!active) {
    g_guest_vo_speech_active.store(false, std::memory_order_release);
  }
}

bool IsGuestVoPassthroughActive() {
  return g_guest_vo_passthrough.load(std::memory_order_acquire);
}

bool IsGuestVoSpeechEnergyActive() {
  return g_guest_vo_speech_active.load(std::memory_order_acquire);
}

void SetAudioDumpWavArmed(bool armed) {
  g_wav_armed.store(armed, std::memory_order_release);
}

bool IsAudioDumpWavArmed() {
  return g_wav_armed.load(std::memory_order_acquire);
}

void SetAudioDumpExpectedFrames(uint64_t expected_frames) {
  g_wav_expected_frames.store(expected_frames, std::memory_order_release);
}

bool IsFmodOutputLastNative() {
  return g_fmod_last_block_native.load(std::memory_order_acquire);
}

void SetXenosAudioTapEnabled(bool enabled) {
  if (enabled) {
    std::lock_guard lock(g_xenos_tap_init_mutex);
    if (!g_xenos_tap_storage) {
      g_xenos_tap_storage = std::make_unique<cobalt::diagnostics::LockFreeStereoPcmRing>(
          cobalt::diagnostics::LockFreeStereoPcmRing::kDefaultCapacityFrames);
      g_xenos_tap_storage->set_sample_rate(48000u);
    }
    g_xenos_tap_ring.store(g_xenos_tap_storage.get(), std::memory_order_release);
  }
  g_xenos_tap_enabled.store(enabled, std::memory_order_release);
}

bool IsXenosAudioTapEnabled() { return g_xenos_tap_enabled.load(std::memory_order_acquire); }

uint32_t CopyRecentXenosPcm(float* out_interleaved_lr, uint32_t max_frames,
                            uint32_t* out_sample_rate) {
  auto* ring = g_xenos_tap_ring.load(std::memory_order_acquire);
  if (!ring) {
    if (out_sample_rate) *out_sample_rate = 48000u;
    return 0u;
  }
  return ring->CopyRecent(out_interleaved_lr, max_frames, out_sample_rate);
}

void FlushAudioDumpWav() {
  std::lock_guard lock(g_wav_mutex);
  g_wav_finalized = true;
  CloseWavDumpLocked();
}

}  // namespace cobalt::guest_native

COBALT_GUEST_NATIVE(821E5FA8, ::cobalt::guest_native::fmod_xaudio1_submit)
