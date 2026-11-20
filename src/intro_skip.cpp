// Cobalt Shift - Forza Motorsport 3 on ShiftGlue
//
// Skipping the boot sequence: the disclaimer, the ESRB screen, the Turn 10,
// Microsoft Game Studios and Dolby logos and the Forza intro video, after
// FM3-ReGPU's src/hooks/boot_options.cpp (same default.xex, v0.0.0.8).
//
// sub_8225A870 builds the sequence (up to 8 entries of 240 bytes, each with
// its duration in seconds as a big-endian double at +160: disclaimer 6 s,
// ESRB 4 s when shown, Turn 10 10 s, MGS 10 s, Dolby 5 s, intro 70 s) and
// hands it to the sequencer's setter, sub_822BD7B8 (this r3, entries r4).
// The sequencer moves on by time, so cutting each duration to a few frames
// runs the game's own path through every screen. Loading screens use the
// same setter; the boot sequence is the one with 10, 10, 5 and 70 s in a row.
// The game's own disablesplashintro option has no reader left in retail.
//
// The title screen's attract video (played after a while idle on "Press A
// to start") is another path and still plays.

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

REXCVAR_DEFINE_BOOL(cobalt_skip_intro, true, "Cobalt",
                    "Skip the legal and ESRB screens, the logos and the intro video at boot")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// Loading screens go through the same sequencer: an entry whose duration
// is -1 runs until the load finishes, but first waits its start delay (a
// double at +152, 0.75 s from 0x820102E0 in sub_8231CC90's loading
// sequences) and a 750 at +224 handed to the widget set-up sub_822D2BC8 (its
// transition). Between a menu's Start Race and the next screen the game sat
// idle about 1.65 s with no I/O; the loads' file reads take ~70 ms. Fast
// loading zeroes both on loading entries; zero is the same bits as an
// integer or a float, whichever +224 is.
REXCVAR_DEFINE_BOOL(cobalt_fast_loading, false, "Cobalt",
                    "Start loading screens at once, without the console's start delay "
                    "and transition")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(cobalt_sequence_log, false, "Cobalt",
                    "Log every screen sequence the game starts (diagnostics)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
constexpr uint32_t kEntrySize = 240;
constexpr uint32_t kEntries = 8;
constexpr uint32_t kDurationOffset = 160;
constexpr double kShort = 0.05;  // seconds, as FM2's and FM3-ReGPU's skips use
std::atomic<bool> g_done{false};

double LoadDouble(const uint8_t* at) {
  uint64_t raw;
  std::memcpy(&raw, at, 8);
  raw = rex::byte_swap(raw);
  double value;
  std::memcpy(&value, &raw, 8);
  return value;
}

void StoreDouble(uint8_t* at, double value) {
  uint64_t raw;
  std::memcpy(&raw, &value, 8);
  raw = rex::byte_swap(raw);
  std::memcpy(at, &raw, 8);
}
}  // namespace

// At the sequencer setter's first instruction (config/analysis/default.toml).
void CobaltIntroSequence(PPCRegister& r4) {
  if (!r4.u32) return;
  auto* memory = rex::system::kernel_state()->memory();
  auto* entries = memory->TranslateVirtual<uint8_t*>(r4.u32);
  {
    const bool log = REXCVAR_GET(cobalt_sequence_log);
    const bool fast = REXCVAR_GET(cobalt_fast_loading);
    std::string text;
    uint32_t sped = 0;
    for (uint32_t i = 0; i < kEntries; ++i) {
      uint8_t* entry = entries + i * kEntrySize;
      const double delay = LoadDouble(entry + 152);
      const double length = LoadDouble(entry + kDurationOffset);
      uint32_t type, extra;
      std::memcpy(&type, entry + 144, 4);
      std::memcpy(&extra, entry + 224, 4);
      type = rex::byte_swap(type);
      extra = rex::byte_swap(extra);
      if (log) {
        text += fmt::format(" [{}: type {:08X} delay {:.3f} length {:.3f} +224 {:08X}]", i, type,
                            delay, length, extra);
      }
      if (fast && length == -1.0 && (delay > 0.0 || extra)) {
        StoreDouble(entry + 152, 0.0);
        std::memset(entry + 224, 0, 4);
        ++sped;
      }
    }
    if (log) REXLOG_INFO("Sequence {:08X}:{}{}", r4.u32, text,
                         sped ? fmt::format(" (fast loading: {} entries)", sped) : "");
  }
  if (!REXCVAR_GET(cobalt_skip_intro) || g_done.load(std::memory_order_relaxed)) {
    return;
  }
  const auto duration = [&](uint32_t i) {
    return LoadDouble(entries + i * kEntrySize + kDurationOffset);
  };
  int last = -1;
  for (uint32_t i = 3; i < kEntries && last < 0; ++i) {
    if (duration(i - 3) == 10 && duration(i - 2) == 10 && duration(i - 1) == 5 &&
        duration(i) == 70) {
      last = int(i);
    }
  }
  if (last < 0) {
    return;
  }
  g_done.store(true, std::memory_order_relaxed);
  std::string list;
  for (int i = 0; i <= last; ++i) {
    list += " " + std::to_string(int(duration(uint32_t(i)))) + " s";
    StoreDouble(entries + uint32_t(i) * kEntrySize + kDurationOffset, kShort);
  }
  REXLOG_INFO("Skipping the boot sequence (legal screens, logos, intro video):{}", list);
}
