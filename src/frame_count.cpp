// Cobalt Shift - Forza Motorsport 3 on ShiftGlue
//
// The F3 overlay's "Render" line counts the game's own frames: ShiftGlue's
// source-frame counter, which a port advances at the title's frame boundary
// (Pinyon Shift at FH1's VdSwap). FM3 calls VdSwap from one place
// (sub_824AF280, the bl at 0x824AF4F4); right after it, each call is one frame. Without
// it the line read 0 and only "Present" counted.

#include <atomic>
#include <cstdint>

#include <rex/perf/counter.h>
#include <rex/ppc/context.h>

#include "native_renderer/forzatech_bridge/forzatech_bridge.h"

namespace {
std::atomic<uint64_t> g_source_frame_seq{0};
}

void CobaltSourceFrame() {
  const uint64_t seq = g_source_frame_seq.fetch_add(1u, std::memory_order_relaxed) + 1u;
  PROFILE_SOURCE_FRAME();
  cobalt::native_renderer::forzatech_bridge::ObserveVdSwap(seq);
}
