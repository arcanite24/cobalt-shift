#include "native_renderer/forzatech_bridge/fm3_world_oids.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace cobalt::native_renderer::forzatech_bridge::fm3_world_oids;

int g_failures = 0;

void Expect(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

void ExpectNear(double a, double b, double eps, const char* msg) {
  if (!std::isfinite(a) || !std::isfinite(b) || std::fabs(a - b) > eps) {
    std::fprintf(stderr, "FAIL: %s (got %.6f, expected %.6f, eps=%.6f)\n", msg, a, b, eps);
    ++g_failures;
  }
}

struct FakeGuestMem {
  std::unordered_map<uint32_t, uint8_t> bytes;

  void WriteU8(uint32_t addr, uint8_t v) { bytes[addr] = v; }
  void WriteU16Be(uint32_t addr, uint16_t v) {
    bytes[addr + 0u] = uint8_t((v >> 8) & 0xFFu);
    bytes[addr + 1u] = uint8_t(v & 0xFFu);
  }
  void WriteU32Be(uint32_t addr, uint32_t v) {
    bytes[addr + 0u] = uint8_t((v >> 24) & 0xFFu);
    bytes[addr + 1u] = uint8_t((v >> 16) & 0xFFu);
    bytes[addr + 2u] = uint8_t((v >> 8) & 0xFFu);
    bytes[addr + 3u] = uint8_t(v & 0xFFu);
  }
  void WriteF32Be(uint32_t addr, float f) {
    uint32_t u = 0u;
    std::memcpy(&u, &f, 4u);
    WriteU32Be(addr, u);
  }

  bool ReadU8(uint32_t addr, uint8_t& out) const {
    auto it = bytes.find(addr);
    if (it == bytes.end()) return false;
    out = it->second;
    return true;
  }
  bool ReadU16(uint32_t addr, uint16_t& out) const {
    uint8_t b0 = 0u, b1 = 0u;
    if (!ReadU8(addr, b0) || !ReadU8(addr + 1u, b1)) return false;
    out = uint16_t((uint16_t(b0) << 8) | b1);
    return true;
  }
  bool ReadU32(uint32_t addr, uint32_t& out) const {
    uint8_t b0 = 0u, b1 = 0u, b2 = 0u, b3 = 0u;
    if (!ReadU8(addr, b0) || !ReadU8(addr + 1u, b1) || !ReadU8(addr + 2u, b2) ||
        !ReadU8(addr + 3u, b3)) {
      return false;
    }
    out = (uint32_t(b0) << 24) | (uint32_t(b1) << 16) | (uint32_t(b2) << 8) | uint32_t(b3);
    return true;
  }
  bool ReadF32(uint32_t addr, float& out) const {
    uint32_t u = 0u;
    if (!ReadU32(addr, u)) return false;
    std::memcpy(&out, &u, 4u);
    return true;
  }
};

// Structural verifier helper used by both positive assertions and negative controls.
bool VerifyHiddenOidsContain(const std::vector<uint32_t>& actual_sorted, uint64_t actual_hash,
                             const std::vector<uint32_t>& required_oids, std::string& out_err) {
  const uint64_t expected_hash = ComputeHiddenWorldOidsHash(actual_sorted.data(), actual_sorted.size());
  if (expected_hash != actual_hash) {
    out_err = "hidden_world_oids_hash mismatch";
    return false;
  }
  for (uint32_t oid : required_oids) {
    if (!std::binary_search(actual_sorted.begin(), actual_sorted.end(), oid)) {
      out_err = "missing required hidden OID " + std::to_string(oid);
      return false;
    }
  }
  return true;
}

bool VerifyExactChassisTransform(const double actual_pos[3], const double expected_pos[3],
                                 uint8_t exact_flag, std::string& out_err) {
  if (exact_flag != 1u) {
    out_err = "exact_chassis_transform must be 1";
    return false;
  }
  for (int i = 0; i < 3; ++i) {
    if (std::fabs(actual_pos[i] - expected_pos[i]) > 1e-4) {
      out_err = "chassis ground/origin mismatch on axis " + std::to_string(i);
      return false;
    }
  }
  return true;
}

void TestTrackPvsExtractionAndShowroomFallback() {
  FakeGuestMem mem;
  constexpr uint32_t kTrack = 0x40000000u;
  constexpr uint32_t kVecBase = 0x40100000u;
  constexpr uint32_t kInstBase = 0x40200000u;
  constexpr uint32_t kBitsSlot1 = 0x40300000u;
  constexpr uint32_t kGrpStateBase = 0x40400000u;
  constexpr uint32_t kCellStateBase = 0x40410000u;
  constexpr uint32_t kCellsPtrBase = 0x40420000u;
  constexpr uint32_t kCell0 = 0x40430000u;
  constexpr uint32_t kCell1 = 0x40430100u;
  constexpr uint32_t kCell0Directs = 0x40430200u;
  constexpr uint32_t kCell1Directs = 0x40430240u;
  constexpr uint32_t kCell1Groups = 0x40430280u;
  constexpr uint32_t kCsrBase = 0x40440000u;
  constexpr uint32_t kCount = 16u;

  mem.WriteU32Be(kTrack + kTrackInstancesVecBegin, kVecBase);
  mem.WriteU32Be(kTrack + kTrackInstancesVecEnd, kVecBase + kCount * 4u);
  mem.WriteU32Be(kTrack + kTrackVisibleBitsetSlot, 1u);
  mem.WriteU32Be(kTrack + kTrackVisibleBitsetBase + 0u * kTrackVisibleBitsetStride, 0u);
  mem.WriteU32Be(kTrack + kTrackVisibleBitsetBase + 1u * kTrackVisibleBitsetStride, kBitsSlot1);

  // Active PVS zones: [3, 7, -1, -1, -1, -1]
  mem.WriteU32Be(kTrack + kTrackActivePvsZonesCurr + 0u, 3u);
  mem.WriteU32Be(kTrack + kTrackActivePvsZonesCurr + 4u, 7u);
  for (uint32_t z = 2u; z < kTrackMaxActivePvsZones; ++z) {
    mem.WriteU32Be(kTrack + kTrackActivePvsZonesCurr + z * 4u, 0xFFFFFFFFu);
  }

  // Self-indexing CSR table (3 groups -> header offsets at [0..3], items at [4..]):
  //   group 0 -> [0, 1, 2]
  //   group 1 -> [3, 4]
  //   group 2 -> [5, 6]
  const uint32_t csr_vals[] = {
      4u, 7u, 9u, 11u,  // offsets[0..3]
      0u, 1u, 2u,       // group 0 items
      3u, 4u,           // group 1 items
      5u, 6u            // group 2 items
  };
  constexpr uint32_t kCsrLen = uint32_t(sizeof(csr_vals) / sizeof(csr_vals[0]));
  mem.WriteU32Be(kTrack + kTrackGroupCsrVecBegin, kCsrBase);
  mem.WriteU32Be(kTrack + kTrackGroupCsrVecEnd, kCsrBase + kCsrLen * 4u);
  for (uint32_t i = 0u; i < kCsrLen; ++i) {
    mem.WriteU32Be(kCsrBase + i * 4u, csr_vals[i]);
  }

  // Group refcounts (track+1472, 2B/group): group 0 active (ref=1), group 1 inactive (ref=0),
  // group 2 inactive here (ref=0) and referenced by inactive cell 1.
  mem.WriteU32Be(kTrack + kTrackGroupStateVecBegin, kGrpStateBase);
  mem.WriteU32Be(kTrack + kTrackGroupStateVecEnd, kGrpStateBase + 3u * kTrackGroupStateStride);
  mem.WriteU8(kGrpStateBase + 0u * kTrackGroupStateStride, 1u);
  mem.WriteU8(kGrpStateBase + 1u * kTrackGroupStateStride, 0u);
  mem.WriteU8(kGrpStateBase + 2u * kTrackGroupStateStride, 0u);

  // Cells (track+1496 3B/cell + track+1752 CPVSZone*[]):
  //   cell 0 (active, ref=1): direct IDs [7, 8]
  //   cell 1 (inactive, ref=0): direct IDs [9, 10], group IDs [2] (IDs 5, 6)
  //   IDs 11..14 are unreferenced by any PVS group/cell (always-visible trackwide -> NEVER hidden).
  //   ID 15 is unreferenced AND has inst+160 bit 0 set.
  mem.WriteU32Be(kTrack + kTrackCellStateVecBegin, kCellStateBase);
  mem.WriteU32Be(kTrack + kTrackCellStateVecEnd, kCellStateBase + 2u * kTrackCellStateStride);
  mem.WriteU8(kCellStateBase + 0u * kTrackCellStateStride, 1u);
  mem.WriteU8(kCellStateBase + 1u * kTrackCellStateStride, 0u);

  mem.WriteU32Be(kTrack + kTrackCellsVecBegin, kCellsPtrBase);
  mem.WriteU32Be(kTrack + kTrackCellsVecEnd, kCellsPtrBase + 2u * 4u);
  mem.WriteU32Be(kCellsPtrBase + 0u, kCell0);
  mem.WriteU32Be(kCellsPtrBase + 4u, kCell1);

  mem.WriteU16Be(kCell0 + kPvsCellGroupCount, 0u);
  mem.WriteU16Be(kCell0 + kPvsCellDirectCount, 2u);
  mem.WriteU32Be(kCell0 + kPvsCellGroupsPtr, 0u);
  mem.WriteU32Be(kCell0 + kPvsCellDirectsPtr, kCell0Directs);
  mem.WriteU16Be(kCell0Directs + 0u, 7u);
  mem.WriteU16Be(kCell0Directs + 2u, 8u);

  mem.WriteU16Be(kCell1 + kPvsCellGroupCount, 1u);
  mem.WriteU16Be(kCell1 + kPvsCellDirectCount, 2u);
  mem.WriteU32Be(kCell1 + kPvsCellGroupsPtr, kCell1Groups);
  mem.WriteU32Be(kCell1 + kPvsCellDirectsPtr, kCell1Directs);
  mem.WriteU16Be(kCell1Directs + 0u, 9u);
  mem.WriteU16Be(kCell1Directs + 2u, 10u);
  mem.WriteU16Be(kCell1Groups + 0u, 2u);

  // NC-C3-4 guard: per-frame streaming queue dedup bitset (track+1712) is CLEARED to 0 every
  // frame at 0x8284BED4. Even when all bitset bytes and inst+160 flags for IDs 0..2, 7..8 are 0,
  // active refcounts in track+1472/1496 MUST keep them visible!
  mem.WriteU8(kBitsSlot1 + 0u, 0x00u);
  mem.WriteU8(kBitsSlot1 + 1u, 0x00u);
  for (uint32_t i = 0u; i < kCount; ++i) {
    const uint32_t inst = kInstBase + i * 256u;
    mem.WriteU32Be(kVecBase + i * 4u, inst);
    const uint16_t flags = (i == 15u) ? kTrackInstFlagVisible : 0u;
    mem.WriteU16Be(inst + kTrackInstFlags, flags);
  }

  Fm3TrackPvsSnapshot snap{};
  const bool ok = ExtractFm3TrackPvsState(
      kTrack, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
      [&](uint32_t a, uint16_t& v) { return mem.ReadU16(a, v); },
      [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); }, snap);

  // Hidden must be EXACTLY the PVS-managed inactive IDs: [3, 4, 5, 6, 9, 10] (6 hidden, 10 visible).
  Expect(ok && snap.valid, "ExtractFm3TrackPvsState succeeds on populated FM3 track");
  Expect(snap.total_instances == 16u, "PVS total_instances == 16");
  Expect(snap.visible_instances == 10u,
         "PVS visible_instances == 10 (5 active PVS + 5 always-visible unmanaged)");
  Expect(snap.pvs_hidden_oids.size() == 6u, "PVS hidden OIDs count == 6 ([3,4,5,6,9,10])");
  const std::vector<uint32_t> expected_hidden = {3u, 4u, 5u, 6u, 9u, 10u};
  Expect(snap.pvs_hidden_oids == expected_hidden,
         "NC-C3-4: cleared stream-queue bitset never hides active PVS or always-visible IDs");
  Expect(snap.active_zones[0] == 3 && snap.active_zones[1] == 7 && snap.active_zones[2] == -1,
         "PVS active_zones decoded accurately");

  // Showroom / pre-init unpopulated PVS refcounts (all zero refcounts -> never blanks world).
  mem.WriteU8(kGrpStateBase + 0u * kTrackGroupStateStride, 0u);
  mem.WriteU8(kCellStateBase + 0u * kTrackCellStateStride, 0u);
  mem.WriteU16Be(kInstBase + 15u * 256u + kTrackInstFlags, 0u);
  Fm3TrackPvsSnapshot showroom_snap{};
  const bool ok_sr = ExtractFm3TrackPvsState(
      kTrack, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
      [&](uint32_t a, uint16_t& v) { return mem.ReadU16(a, v); },
      [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); }, showroom_snap);
  Expect(ok_sr && showroom_snap.valid && !showroom_snap.pvs_bitset_active,
         "Unpopulated showroom PVS marks pvs_bitset_active=false");
  Expect(showroom_snap.pvs_hidden_oids.empty() && showroom_snap.visible_instances == 16u,
         "Unpopulated showroom PVS emits 0 hidden OIDs (never blanks showroom)");
}

// Wave R2-1: Active CPVSZone+84..+88 direct IDs (& 0x7FFF, sub_8278E440) and unconditional
// secondary/global track instances [base..base+extra-1] (track+2000, sub_8284B668) MUST NOT
// be prematurely hidden even when also listed in an inactive CSR group.
void TestPvsZoneDirectAndSecondaryRangeWithNegativeControl() {
  FakeGuestMem mem;
  constexpr uint32_t kTrack = 0x43000000u;
  constexpr uint32_t kVecBase = 0x43010000u;
  constexpr uint32_t kInstBase = 0x43020000u;
  constexpr uint32_t kCsrBase = 0x43030000u;
  constexpr uint32_t kGrpStateBase = 0x43040000u;
  constexpr uint32_t kZonesBase = 0x43050000u;
  constexpr uint32_t kZone1Directs = 0x43060000u;
  constexpr uint32_t kCount = 8u;

  mem.WriteU32Be(kTrack + kTrackInstancesVecBegin, kVecBase);
  mem.WriteU32Be(kTrack + kTrackInstancesVecEnd, kVecBase + kCount * 4u);
  for (uint32_t i = 0u; i < kCount; ++i) {
    const uint32_t inst = kInstBase + i * 256u;
    mem.WriteU32Be(kVecBase + i * 4u, inst);
    mem.WriteU16Be(inst + kTrackInstFlags, 0u);
  }

  // Group 0 (active) = [0, 1]; Group 1 (inactive) = [2, 3, 6, 7].
  // ID 2 is a pit-lane bay ALSO listed in active zone 1 direct objects (with high bit 0x8000 set).
  // IDs 6..7 are unconditional secondary/global instances (primary=6, secondary=2, track+2305=0).
  const uint32_t csr_data[] = {3u, 5u, 9u, 0u, 1u, 2u, 3u, 6u, 7u};
  mem.WriteU32Be(kTrack + kTrackGroupCsrVecBegin, kCsrBase);
  mem.WriteU32Be(kTrack + kTrackGroupCsrVecEnd, kCsrBase + uint32_t(sizeof(csr_data)));
  for (size_t i = 0; i < sizeof(csr_data) / sizeof(csr_data[0]); ++i) {
    mem.WriteU32Be(kCsrBase + uint32_t(i) * 4u, csr_data[i]);
  }
  mem.WriteU32Be(kTrack + kTrackGroupStateVecBegin, kGrpStateBase);
  mem.WriteU32Be(kTrack + kTrackGroupStateVecEnd, kGrpStateBase + 2u * kTrackGroupStateStride);
  mem.WriteU8(kGrpStateBase + 0u, 1u);
  mem.WriteU8(kGrpStateBase + 2u, 0u);

  // Active zone 1 in track+2760; 2 zones at kZonesBase (132B stride).
  mem.WriteU32Be(kTrack + kTrackActivePvsZonesCurr + 0u, 1u);
  mem.WriteU32Be(kTrack + kTrackActivePvsZonesCurr + 4u, 0xFFFFFFFFu);
  mem.WriteU32Be(kTrack + kTrackPvsZonesVecBegin, kZonesBase);
  mem.WriteU32Be(kTrack + kTrackPvsZonesVecEnd, kZonesBase + 2u * kTrackPvsZoneStride);
  const uint32_t kZone1 = kZonesBase + kTrackPvsZoneStride;
  mem.WriteU32Be(kZone1 + kPvsZoneDirectIdsBegin, kZone1Directs);
  mem.WriteU32Be(kZone1 + kPvsZoneDirectIdsEnd, kZone1Directs + 2u);
  mem.WriteU16Be(kZone1Directs, uint16_t(0x8000u | 2u));  // bit 15 flag + ID 2

  // Primary range [0..5] (6 * 60B), Secondary range [6..7] (2 * 60B), suppress flag = 0.
  mem.WriteU8(kTrack + kTrackSuppressSecondaryFlag, 0u);
  mem.WriteU32Be(kTrack + kTrackPrimaryBoundsBegin, 0x43100000u);
  mem.WriteU32Be(kTrack + kTrackPrimaryBoundsEnd, 0x43100000u + 6u * kTrackBoundsEntryStride);
  mem.WriteU32Be(kTrack + kTrackSecondaryBoundsBegin, 0x43200000u);
  mem.WriteU32Be(kTrack + kTrackSecondaryBoundsEnd, 0x43200000u + 2u * kTrackBoundsEntryStride);

  Fm3TrackPvsSnapshot snap{};
  const bool ok = ExtractFm3TrackPvsState(
      kTrack, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
      [&](uint32_t a, uint16_t& v) { return mem.ReadU16(a, v); },
      [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); }, snap);
  // Only ID 3 is hidden; ID 2 (zone direct) and IDs 6,7 (secondary range) MUST remain visible!
  const std::vector<uint32_t> expected_only_3 = {3u};
  Expect(ok && snap.valid && snap.pvs_hidden_oids == expected_only_3,
         "R2-1 PVS: active zone direct ID (2) & secondary range (6,7) stay visible");

  // Negative Control NC-R2-1: Remove ID 2 from active zone directs & set suppress_secondary=1 ->
  // IDs 2, 3, 6, 7 MUST now be hidden!
  mem.WriteU32Be(kZone1 + kPvsZoneDirectIdsEnd, kZone1Directs);
  mem.WriteU8(kTrack + kTrackSuppressSecondaryFlag, 1u);
  Fm3TrackPvsSnapshot nc_snap{};
  const bool ok_nc = ExtractFm3TrackPvsState(
      kTrack, [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
      [&](uint32_t a, uint16_t& v) { return mem.ReadU16(a, v); },
      [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); }, nc_snap);
  const std::vector<uint32_t> expected_nc = {2u, 3u, 6u, 7u};
  Expect(ok_nc && nc_snap.valid && nc_snap.pvs_hidden_oids == expected_nc,
         "NC-R2-1: removing zone direct & suppressing secondary hides IDs [2,3,6,7]");
}

void TestWorldCollObjSmashablesAndOidMergeWithNegativeControls() {
  FakeGuestMem mem;
  constexpr uint32_t kSess = 0x41000000u;
  constexpr uint32_t kMan = 0x41010000u;
  constexpr uint32_t kVec = 0x41020000u;
  constexpr uint32_t kObj0 = 0x41030000u;
  constexpr uint32_t kObj1 = 0x41031000u;
  constexpr uint32_t kObj2 = 0x41032000u;
  constexpr uint32_t kColl1 = 0x41040000u;
  constexpr uint32_t kIColl1 = kColl1 + kCollObjDeltaFromIColl;
  constexpr uint32_t kColl2 = 0x41050000u;
  constexpr uint32_t kIColl2 = kColl2 + kCollObjDeltaFromIColl;

  mem.WriteU32Be(kSess + kRaceSessionWorldCollObjMan, kMan);
  mem.WriteU32Be(kMan + kWorldCollManObjsBegin, kVec);
  mem.WriteU32Be(kMan + kWorldCollManObjsEnd, kVec + 12u);
  mem.WriteU32Be(kVec + 0u, kObj0);
  mem.WriteU32Be(kVec + 4u, kObj1);
  mem.WriteU32Be(kVec + 8u, kObj2);

  // Entry 0: intact brake marker (track_obj_id=4, disturbed=0).
  mem.WriteU32Be(kObj0, kWorldCollObjVtable);
  mem.WriteU32Be(kObj0 + kWorldCollObjTrackObjId, 4u);
  mem.WriteU8(kObj0 + kWorldCollObjDisturbed, 0u);

  // Entry 1: disturbed & awake brake marker (track_obj_id=9, disturbed=1, is_sleeping=0).
  mem.WriteU32Be(kObj1, kWorldCollObjVtable);
  mem.WriteU32Be(kObj1 + kWorldCollObjIColl, kIColl1);
  mem.WriteU32Be(kObj1 + kWorldCollObjTrackObjId, 9u);
  mem.WriteU8(kObj1 + kWorldCollObjDisturbed, 1u);
  mem.WriteU8(kIColl1 + kICollObjIsSleeping, 0u);
  mem.WriteF32Be(kColl1 + kCollObjPos + 0u, 12.5f);
  mem.WriteF32Be(kColl1 + kCollObjPos + 4u, 1.25f);
  mem.WriteF32Be(kColl1 + kCollObjPos + 8u, -33.0f);
  mem.WriteF32Be(kColl1 + kCollObjBasisRx + 0u, 1.0f);
  mem.WriteF32Be(kColl1 + kCollObjBasisRx + 4u, 0.0f);
  mem.WriteF32Be(kColl1 + kCollObjBasisRx + 8u, 0.0f);
  mem.WriteF32Be(kColl1 + kCollObjBasisRy + 0u, 0.0f);
  mem.WriteF32Be(kColl1 + kCollObjBasisRy + 4u, 1.0f);
  mem.WriteF32Be(kColl1 + kCollObjBasisRy + 8u, 0.0f);
  mem.WriteF32Be(kColl1 + kCollObjBasisRz + 0u, 0.0f);
  mem.WriteF32Be(kColl1 + kCollObjBasisRz + 4u, 0.0f);
  mem.WriteF32Be(kColl1 + kCollObjBasisRz + 8u, 1.0f);

  // Entry 2: disturbed & settled tire wall (track_obj_id=14, disturbed=1, is_sleeping=1).
  mem.WriteU32Be(kObj2, kWorldCollObjVtable);
  mem.WriteU32Be(kObj2 + kWorldCollObjIColl, kIColl2);
  mem.WriteU32Be(kObj2 + kWorldCollObjTrackObjId, 14u);
  mem.WriteU8(kObj2 + kWorldCollObjDisturbed, 1u);
  mem.WriteU8(kIColl2 + kICollObjIsSleeping, 1u);
  mem.WriteF32Be(kColl2 + kCollObjPos + 0u, -4.0f);
  mem.WriteF32Be(kColl2 + kCollObjPos + 4u, 0.5f);
  mem.WriteF32Be(kColl2 + kCollObjPos + 8u, 88.0f);
  mem.WriteF32Be(kColl2 + kCollObjBasisRx + 0u, 1.0f);
  mem.WriteF32Be(kColl2 + kCollObjBasisRx + 4u, 0.0f);
  mem.WriteF32Be(kColl2 + kCollObjBasisRx + 8u, 0.0f);
  mem.WriteF32Be(kColl2 + kCollObjBasisRy + 0u, 0.0f);
  mem.WriteF32Be(kColl2 + kCollObjBasisRy + 4u, 1.0f);
  mem.WriteF32Be(kColl2 + kCollObjBasisRy + 8u, 0.0f);
  mem.WriteF32Be(kColl2 + kCollObjBasisRz + 0u, 0.0f);
  mem.WriteF32Be(kColl2 + kCollObjBasisRz + 4u, 0.0f);
  mem.WriteF32Be(kColl2 + kCollObjBasisRz + 8u, 1.0f);

  std::vector<uint32_t> disturbed_oids;
  std::vector<ShiftSmashableBodyState> smashables;
  uint32_t total_objs = 0u;
  const bool ok = ExtractFm3WorldCollObjState(
      kSess, /*negate_world_z=*/false,
      [&](uint32_t a, uint32_t& v) { return mem.ReadU32(a, v); },
      [&](uint32_t a, uint8_t& v) { return mem.ReadU8(a, v); },
      [&](uint32_t a, float& v) { return mem.ReadF32(a, v); }, disturbed_oids, smashables,
      &total_objs);

  Expect(ok && total_objs == 3u, "ExtractFm3WorldCollObjState reads 3 world coll objects");
  Expect(disturbed_oids.size() == 2u && disturbed_oids[0] == 9u && disturbed_oids[1] == 14u,
         "Disturbed OIDs contain exact disturbed brake marker (9) + tire wall (14), not intact (4)");
  Expect(smashables.size() == 2u, "Emits 2 live smashable bodies");
  if (smashables.size() == 2u) {
    Expect(smashables[0].global_index == 9 && smashables[0].newly_broken == 1u &&
               smashables[0].hide_radius == 0.0f,
           "Awake brake marker has global_index=9, newly_broken=1, hide_radius=0 (OID-authoritative)");
    ExpectNear(smashables[0].pos[0], 12.5, 1e-5, "Awake brake marker pos.x");
    ExpectNear(smashables[0].pos[2], -33.0, 1e-5, "Awake brake marker pos.z");
    Expect(smashables[1].global_index == 14 && smashables[1].newly_broken == 0u,
           "Settled tire wall has global_index=14, newly_broken=0");
  }

  // Merge with PVS hidden OIDs (including duplicate 14 to test dedupe + sorting).
  std::vector<uint32_t> merged = {20u, 14u, 3u};
  merged.insert(merged.end(), disturbed_oids.begin(), disturbed_oids.end());
  const uint64_t hash = FinalizeHiddenWorldOids(merged);
  Expect(merged.size() == 4u && merged[0] == 3u && merged[1] == 9u && merged[2] == 14u &&
             merged[3] == 20u,
         "FinalizeHiddenWorldOids sorts and deduplicates merged PVS + disturbed OIDs");

  std::string err;
  Expect(VerifyHiddenOidsContain(merged, hash, {9u, 14u}, err),
         "Positive OID verification passes for disturbed brake marker (9) & tire wall (14)");

  // NEGATIVE CONTROL NC-C3-1: Drop disturbed brake-marker OID 9 and prove verification FAILS loudly.
  std::vector<uint32_t> dropped = {3u, 14u, 20u};
  const uint64_t dropped_hash = ComputeHiddenWorldOidsHash(dropped.data(), dropped.size());
  Expect(dropped_hash != hash, "NC-C3-1: dropping active OID 9 changes FNV-1a hash");
  std::string nc_err;
  const bool nc_pass = VerifyHiddenOidsContain(dropped, dropped_hash, {9u, 14u}, nc_err);
  Expect(!nc_pass && nc_err.find("9") != std::string::npos,
         "NC-C3-1: verifier rejects dropped active OID and names OID 9");
}

void TestRibbonAndTrackGenStaleGuardNegativeControl() {
  Fm3WorldOidsStore store;
  Fm3TrackPvsSnapshot snap{};
  snap.valid = true;
  snap.track_gen = 5u;
  snap.frame_seq = 100u;
  snap.ribbon_name = "ribbon_00";
  snap.total_instances = 50u;
  snap.visible_instances = 20u;
  snap.pvs_hidden_oids = {1u, 2u, 3u};
  store.Publish(snap);

  Fm3TrackPvsSnapshot out{};
  Expect(store.SnapshotForFrame(5u, "ribbon_00", 105u, out) && out.pvs_hidden_oids.size() == 3u,
         "Store returns snapshot for matching track_gen, ribbon_name, and fresh frame_seq");

  // NEGATIVE CONTROL NC-C3-2: Mismatched ribbon, track_gen, or stale frame MUST fail!
  Expect(!store.SnapshotForFrame(5u, "ribbon_04", 105u, out),
         "NC-C3-2: mismatched ribbon_name (ribbon_04 vs ribbon_00) rejected");
  Expect(!store.SnapshotForFrame(6u, "ribbon_00", 105u, out),
         "NC-C3-2: mismatched track_gen (6 vs 5) rejected");
  Expect(!store.SnapshotForFrame(5u, "ribbon_00", 131u, out),
         "NC-C3-2: stale frame_seq (>30 frames old) rejected");
}

void TestExactChassisAndShowroomGroundTransformsWithNegativeControls() {
  ExpectNear(kRetiredShowroomGroundLift, 0.0, 1e-9, "Showroom ground-lift hack retired (0.0)");
  ExpectNear(kRetiredRaceCarYOffset, 0.0, 1e-9, "Race car Y-offset hack retired (0.0)");

  // Positive Test 3: Race chassis exact origin (90-degree yaw around Y: rx=(0,0,-1), ry=(0,1,0), rz=(1,0,0)).
  const float pos_cg[3] = {100.0f, 5.50f, -200.0f};
  const float rx_raw[3] = {0.0f, 0.0f, -1.0f};
  const float ry_raw[3] = {0.0f, 1.0f, 0.0f};
  const float rz_raw[3] = {1.0f, 0.0f, 0.0f};
  const float local_ofs[3] = {0.05f, -0.42f, 0.18f};
  double race_pos[3]{};
  float race_quat[4]{};
  uint8_t race_exact = 0u;
  const bool race_ok = ComputeFm3RaceChassisOrigin(pos_cg, rx_raw, ry_raw, rz_raw, local_ofs,
                                                   /*negate_world_z=*/false, 0.0, race_pos,
                                                   race_quat, race_exact);
  // Expected: pos_cg + 0.05*(0,0,-1) + (-0.42)*(0,1,0) + 0.18*(1,0,0) = (100.18, 5.08, -200.05).
  const double expected_race[3] = {100.18, 5.08, -200.05};
  std::string err;
  Expect(race_ok && VerifyExactChassisTransform(race_pos, expected_race, race_exact, err),
         "Exact race car origin matches pos_CG + R * local_origin_offset with exact_chassis_transform=1");

  // Positive Test 4: Showroom ground transform (CCarPresentation+80 with det=-1 row-2 Z-flip).
  const float pres80[16] = {
      1.0f, 0.0f, 0.0f, 0.0f,
      0.0f, 1.0f, 0.0f, 0.0f,
      0.0f, 0.0f, -1.0f, 0.0f,  // M_4368 = diag(1,1,-1,1) flips row 2!
      2.5f, 0.34f, -1.25f, 1.0f,
  };
  double sr_pos[3]{};
  float sr_quat[4]{};
  uint8_t sr_exact = 0u;
  const bool sr_ok =
      ComputeFm3ShowroomChassisTransform(pres80, /*negate_world_z=*/false, sr_pos, sr_quat, sr_exact);
  const double expected_sr[3] = {2.5, 0.34, -1.25};
  Expect(sr_ok && VerifyExactChassisTransform(sr_pos, expected_sr, sr_exact, err),
         "Exact showroom ground transform matches raw m[12..14] with zero lift & exact_chassis_transform=1");
  ExpectNear(sr_quat[3], 1.0, 1e-5, "Showroom det=-1 row-2 Z-flip undone to identity quaternion");

  // NEGATIVE CONTROL NC-C3-3: Inject retired +0.15m showroom ground lift OR -0.25m race Y offset
  // OR exact_chassis_transform=0 and prove verifier rejects all three!
  double hacked_sr_pos[3] = {sr_pos[0], sr_pos[1] + 0.15, sr_pos[2]};
  std::string nc_err;
  Expect(!VerifyExactChassisTransform(hacked_sr_pos, expected_sr, 1u, nc_err),
         "NC-C3-3a: injecting retired +0.15m showroom ground lift fails loudly");

  double hacked_race_pos[3]{};
  float hacked_race_quat[4]{};
  uint8_t hacked_race_exact = 0u;
  ComputeFm3RaceChassisOrigin(pos_cg, rx_raw, ry_raw, rz_raw, local_ofs, false, -0.25,
                              hacked_race_pos, hacked_race_quat, hacked_race_exact);
  Expect(!VerifyExactChassisTransform(hacked_race_pos, expected_race, hacked_race_exact, nc_err),
         "NC-C3-3b: injecting retired -0.25m race Y-offset hack fails loudly");

  Expect(!VerifyExactChassisTransform(sr_pos, expected_sr, 0u, nc_err),
         "NC-C3-3c: clearing exact_chassis_transform=0 fails loudly");
}

}  // namespace

int main() {
  TestTrackPvsExtractionAndShowroomFallback();
  TestPvsZoneDirectAndSecondaryRangeWithNegativeControl();
  TestWorldCollObjSmashablesAndOidMergeWithNegativeControls();
  TestRibbonAndTrackGenStaleGuardNegativeControl();
  TestExactChassisAndShowroomGroundTransformsWithNegativeControls();
  if (g_failures > 0) {
    std::fprintf(stderr, "fm3_world_oids_tests: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("fm3_world_oids_tests: PASS (all positive + NC-C3-1..3 negative controls)\n");
  return 0;
}
