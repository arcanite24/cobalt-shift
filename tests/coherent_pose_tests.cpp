#include "native_renderer/forzatech_bridge/coherent_pose_snapshot.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>

#define CHECK(cond)                                                                           \
  do {                                                                                        \
    if (!(cond)) {                                                                            \
      std::fprintf(stderr, "CHECK FAILED (%s:%d): %s\n", __FILE__, __LINE__, #cond);          \
      std::exit(1);                                                                           \
    }                                                                                         \
  } while (0)

namespace {

using cobalt::native_renderer::forzatech_bridge::CoherentCarPose;
using cobalt::native_renderer::forzatech_bridge::CoherentPoseRing;
using cobalt::native_renderer::forzatech_bridge::CoherentSimPoseSnapshot;
using cobalt::native_renderer::forzatech_bridge::FindCoherentCarPose;
using cobalt::native_renderer::forzatech_bridge::FindCoherentCarPoseBySlot;

void TestBasicAndMatching() {
  CoherentPoseRing<> ring;
  CoherentSimPoseSnapshot out{};
  CHECK(!ring.ReadLatest(out, 0x1000u, 12u, 1000u, 250'000'000ull));

  CoherentSimPoseSnapshot snap{};
  snap.valid = 1u;
  snap.camera_valid = 1u;
  snap.world_addr = 0x1000u;
  snap.track_id = 12u;
  snap.game_mode = 0u;
  snap.camera_mode = 0u;
  snap.player_stable_id = 0x2000u;
  snap.sim_step_seq = 42u;
  snap.steady_ns = 1'000'000'000ull;
  snap.v_guest[12] = -10.5f;
  snap.car_count = 2u;
  snap.cars[0].stable_id = 0x2000u;
  snap.cars[0].race_slot = 0u;
  snap.cars[0].exact_chassis_transform = 1u;
  snap.cars[0].position[0] = 5.25;
  snap.cars[0].wheels[0].local_centre[0] = -0.85f;
  snap.cars[1].stable_id = 0x2004u;
  snap.cars[1].race_slot = 3u;
  snap.cars[1].position[0] = 12.75;
  CHECK(ring.Publish(snap));

  CHECK(ring.ReadLatest(out, 0x1000u, 12u, 1'100'000'000ull, 250'000'000ull));
  CHECK(out.sim_step_seq == 42u);
  CHECK(out.v_guest[12] == -10.5f);
  const CoherentCarPose* car = FindCoherentCarPose(out, 0x2000u);
  CHECK(car != nullptr && car->position[0] == 5.25 && car->wheels[0].local_centre[0] == -0.85f);
  const CoherentCarPose* by_slot = FindCoherentCarPoseBySlot(out, 3u);
  CHECK(by_slot != nullptr && by_slot->position[0] == 12.75);
  CHECK(FindCoherentCarPose(out, 0x9999u) == nullptr);
  CHECK(FindCoherentCarPoseBySlot(out, 7u) == nullptr);

  // Negative controls: wrong world, wrong track, stale age, or clock rewind MUST fail.
  CHECK(!ring.ReadLatest(out, 0x1004u, 12u, 1'100'000'000ull, 250'000'000ull));
  CHECK(!ring.ReadLatest(out, 0x1000u, 999u, 1'100'000'000ull, 250'000'000ull));
  CHECK(!ring.ReadLatest(out, 0x1000u, 12u, 1'300'000'000ull, 250'000'000ull));
  CHECK(!ring.ReadLatest(out, 0x1000u, 12u, 999'000'000ull, 250'000'000ull));

  // Negative control: newer world's committed slot MUST NOT resurrect an older world's slot.
  snap.world_addr = 0x3000u;
  snap.sim_step_seq = 43u;
  CHECK(ring.Publish(snap));
  CHECK(!ring.ReadLatest(out, 0x1000u, 12u, 1'100'000'000ull, 250'000'000ull));
  CHECK(ring.ReadLatest(out, 0x3000u, 12u, 1'100'000'000ull, 250'000'000ull));
  CHECK(out.sim_step_seq == 43u);
}

void TestTornReadRejectionAndFallback() {
  CoherentPoseRing<> ring;
  CoherentSimPoseSnapshot s1{};
  s1.valid = 1u;
  s1.camera_valid = 1u;
  s1.world_addr = 0x1000u;
  s1.track_id = 12u;
  s1.player_stable_id = 0x2000u;
  s1.sim_step_seq = 1u;
  s1.steady_ns = 1'000'000'000ull;
  s1.car_count = 1u;
  s1.cars[0].stable_id = 0x2000u;
  s1.cars[0].position[0] = 10.0;
  s1.v_guest[0] = 20.0f;
  CHECK(ring.Publish(s1));  // slot 1

  CoherentSimPoseSnapshot s2 = s1;
  s2.sim_step_seq = 2u;
  s2.cars[0].position[0] = 999.0;  // Simulate half-written slot 2.
  s2.v_guest[0] = 0.0f;
  CHECK(ring.Publish(s2));  // slot 2

  // Negative control: mark newest slot 2 as odd (write in progress). Reader MUST skip
  // slot 2 and return coherent slot 1 instead of torn slot 2.
  ring.DebugSetSlotSeq(2u, 3u);
  CoherentSimPoseSnapshot out{};
  CHECK(ring.ReadLatest(out, 0x1000u, 12u, 1'050'000'000ull, 250'000'000ull));
  CHECK(out.sim_step_seq == 1u);
  CHECK(out.cars[0].position[0] == 10.0 && out.v_guest[0] == 20.0f);

  // Negative control: if all committed slots are mid-write, ReadLatest MUST return false.
  ring.DebugSetSlotSeq(1u, 3u);
  CHECK(!ring.ReadLatest(out, 0x1000u, 12u, 1'050'000'000ull, 250'000'000ull));
}

void TestConcurrentWriterReader() {
  CoherentPoseRing<> ring;
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> torn{0u};
  std::atomic<uint64_t> valid_reads{0u};

  std::thread writer([&]() {
    CoherentSimPoseSnapshot s{};
    s.valid = 1u;
    s.camera_valid = 1u;
    s.world_addr = 0x4000u;
    s.track_id = 12u;
    s.player_stable_id = 0x5000u;
    s.car_count = 1u;
    s.cars[0].stable_id = 0x5000u;
    for (uint64_t step = 1u; step <= 100000u; ++step) {
      const double car_x = double(step);
      s.sim_step_seq = step;
      s.steady_ns = step;
      s.cars[0].position[0] = car_x;
      s.cars[0].wheels[0].local_centre[0] = float(car_x + 1.5);
      s.v_guest[12] = float(car_x * 2.0);
      ring.Publish(s);
    }
    stop.store(true, std::memory_order_release);
  });

  CoherentSimPoseSnapshot out{};
  while (!stop.load(std::memory_order_acquire) || valid_reads.load() == 0u) {
    if (ring.ReadLatest(out, 0x4000u, 12u, 0u, 0u)) {
      const double expected_car = double(out.sim_step_seq);
      const float expected_cam = float(expected_car * 2.0);
      const float expected_wheel = float(expected_car + 1.5);
      if (out.cars[0].position[0] != expected_car || out.v_guest[12] != expected_cam ||
          out.cars[0].wheels[0].local_centre[0] != expected_wheel) {
        torn.fetch_add(1u, std::memory_order_relaxed);
      }
      valid_reads.fetch_add(1u, std::memory_order_relaxed);
    }
  }
  writer.join();
  CHECK(torn.load() == 0u);
  CHECK(valid_reads.load() > 0u);
}

}  // namespace

int main() {
  TestBasicAndMatching();
  TestTornReadRejectionAndFallback();
  TestConcurrentWriterReader();
  return 0;
}
