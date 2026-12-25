#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <shift/forzatech_render_api.h>

namespace cobalt::native_renderer::forzatech_bridge {

// Verified FM3 Ultimate Collection (v0.0.0.8, 4D53084D) PVS, WorldCollObj, and
// exact vehicle chassis transform layout constants. Every offset below was
// traced directly in .local/generated/default/cobalt_shift_recomp.*.cpp.
namespace fm3_world_oids {

// FNV-1a 64-bit hash parameters matching shift-engine & horizon1-recomp.
inline constexpr uint64_t kFnv1a64OffsetBasis = 14695981039346656037ull;
inline constexpr uint64_t kFnv1a64Prime = 1099511628211ull;

// CTrackPresentation@Presentation_Unified (vtbl 0x8216997C):
// - sub_8284D2A8 / sub_8284D4B8 / sub_8284D710 / sub_82849878 / sub_82848FB0 /
//   sub_8283CCB0 / sub_8283CD08
// NOTE: track+1712 (double-buffered by *(track+1748)) is ONLY a per-frame
// streaming/activation queue dedup bitset cleared every frame at 0x8284BED4 —
// NOT the full PVS visibility bitset! True persistent PVS visibility lives in
// the group/cell active refcount arrays (track+1472, track+1496) expanded via
// track+1752 (CPVSZone*[]) and track+1824 (self-indexing CSR u32[] table).
inline constexpr uint32_t kTrackGroupStateVecBegin = 1484u;  // track+1472 std::vector (2B/group: +0 s8 curr_ref)
inline constexpr uint32_t kTrackGroupStateVecEnd = 1488u;
inline constexpr uint32_t kTrackGroupStateStride = 2u;
inline constexpr uint32_t kTrackCellStateVecBegin = 1508u;   // track+1496 std::vector (3B/cell: +0 s8 curr_ref)
inline constexpr uint32_t kTrackCellStateVecEnd = 1512u;
inline constexpr uint32_t kTrackCellStateStride = 3u;
inline constexpr uint32_t kTrackInstancesVecBegin = 1556u;   // track+1544 std::vector begin
inline constexpr uint32_t kTrackInstancesVecEnd = 1560u;     // track+1544 std::vector end
inline constexpr uint32_t kTrackVisibleBitsetBase = 1712u;   // per-frame stream-queue dedup bitset (cleared @0x8284BED4)
inline constexpr uint32_t kTrackVisibleBitsetStride = 12u;
inline constexpr uint32_t kTrackVisibleBitsetSlot = 1748u;   // u32 active stream-queue buffer index (0 or 1)
inline constexpr uint32_t kTrackCellsVecBegin = 1764u;       // track+1752 std::vector<CPVSZone*> begin
inline constexpr uint32_t kTrackCellsVecEnd = 1768u;         // track+1752 std::vector<CPVSZone*> end
inline constexpr uint32_t kTrackGroupCsrVecBegin = 1840u;    // track+1824+16 self-indexing CSR u32[] begin
inline constexpr uint32_t kTrackGroupCsrVecEnd = 1844u;      // track+1824+20 self-indexing CSR u32[] end
inline constexpr uint32_t kTrackPvsZonesVecBegin = 1904u;    // track+1888+16 CPVSZone[] (132B stride, sub_8284B668)
inline constexpr uint32_t kTrackPvsZonesVecEnd = 1908u;      // track+1888+20 end
inline constexpr uint32_t kTrackPvsZoneStride = 132u;        // sizeof(CPVSZone)
inline constexpr uint32_t kPvsZoneDirectIdsBegin = 84u;      // zone+84 u16[] direct visible IDs (& 0x7FFF, sub_8278E440)
inline constexpr uint32_t kPvsZoneDirectIdsEnd = 88u;        // zone+88 end
inline constexpr uint32_t kTrackPrimaryBoundsBegin = 1952u;  // track+1940+12 primary PVS instances (60B stride)
inline constexpr uint32_t kTrackPrimaryBoundsEnd = 1956u;    // track+1940+16 end
inline constexpr uint32_t kTrackSecondaryBoundsBegin = 2000u;// track+1988+12 global/unconditional instances (60B stride)
inline constexpr uint32_t kTrackSecondaryBoundsEnd = 2004u;  // track+1988+16 end
inline constexpr uint32_t kTrackBoundsEntryStride = 60u;
inline constexpr uint32_t kTrackSuppressSecondaryFlag = 2305u;  // u8 == 0 -> sub_8284B668 renders secondary range unconditionally
inline constexpr uint32_t kTrackActivePvsZonesCurr = 2760u;  // 6 x i32 active zone IDs (-1 term)
inline constexpr uint32_t kTrackMaxActivePvsZones = 6u;
inline constexpr uint32_t kTrackMaxPvsZones = 4096u;
inline constexpr uint32_t kTrackMaxInstances = 32768u;
inline constexpr uint32_t kTrackMaxPvsGroups = 32768u;
inline constexpr uint32_t kTrackMaxPvsCells = 16384u;
inline constexpr uint32_t kTrackMaxCsrEntries = 262144u;

// CPVSZone / PVS cell record pointed to by track+1752 vector (verified sub_82849878):
inline constexpr uint32_t kPvsCellGroupCount = 32u;   // u16 count of group IDs
inline constexpr uint32_t kPvsCellDirectCount = 34u;  // u16 count of direct instance IDs
inline constexpr uint32_t kPvsCellGroupsPtr = 36u;    // u16[] group IDs -> expand via track+1824 CSR
inline constexpr uint32_t kPvsCellDirectsPtr = 40u;   // u16[] direct instance IDs (0..N-1)

// CTrackRenderModelInstance_Unified (vtbl 0x820015D0):
// - sub_82848EA8 writes *(u16*)(inst + 160) |= flags (bit 0 = queued/visible)
inline constexpr uint32_t kTrackInstFlags = 160u;
inline constexpr uint16_t kTrackInstFlagVisible = 0x0001u;

// CRaceSession / CWorldCollObjMan (vtbl 0x82013BCC) / CWorldCollObj (vtbl 0x82001260):
// - sub_822D5200 / sub_822D4C38 / sub_822D32D0 / sub_822D3328
inline constexpr uint32_t kRaceSessionWorldCollObjMan = 132u;
inline constexpr uint32_t kWorldCollManObjsBegin = 36u;   // man+24 std::vector begin
inline constexpr uint32_t kWorldCollManObjsEnd = 40u;     // man+24 std::vector end
inline constexpr uint32_t kWorldCollObjVtable = 0x82001260u;
inline constexpr uint32_t kWorldCollObjSize = 256u;
inline constexpr uint32_t kWorldCollObjIColl = 4u;        // ICollObj* (= CCollObj + 2400)
inline constexpr uint32_t kWorldCollObjRenderInst = 8u;   // CRenderModelInstance*
inline constexpr uint32_t kWorldCollObjTrackObjId = 240u; // u32 FPVS 0x18 instance index
inline constexpr uint32_t kWorldCollObjDisturbed = 244u;  // u8 set to 1 in sub_822D3328
inline constexpr uint32_t kWorldCollMaxObjs = 512u;

// ICollObj (vtbl 0x820A396C) / CCollObj (= icoll - 2400):
inline constexpr uint32_t kICollObjVtable = 0x820A396Cu;
inline constexpr uint32_t kICollObjIsSleeping = 4u;       // sub_827508D0: 1=at rest, 0=awake
inline constexpr uint32_t kCollObjDeltaFromIColl = 2400u;
inline constexpr uint32_t kCollObjPos = 16u;              // icoll - 2384
inline constexpr uint32_t kCollObjBasisRx = 32u;          // icoll - 2368
inline constexpr uint32_t kCollObjBasisRy = 48u;          // icoll - 2352
inline constexpr uint32_t kCollObjBasisRz = 64u;          // icoll - 2336

// ICarDynamics / CPhysicsBody exact .carbin model origin (sub_82741F78 -> sub_822068B8 ->
// sub_82202020 -> sub_82202078): world_origin = pos_CG + R * local_origin_offset.
inline constexpr int32_t kDynamicsPosCg = -2384;
inline constexpr int32_t kDynamicsBasisRx = -2368;
inline constexpr int32_t kDynamicsBasisRy = -2352;
inline constexpr int32_t kDynamicsBasisRz = -2336;
inline constexpr int32_t kDynamicsLocalOriginOffset = -2064;  // CPhysicsBody + 336

// Caps matching ShiftFrameDesc / bridge snapshot budgets.
inline constexpr size_t kMaxHiddenWorldOids = 4096u;
inline constexpr size_t kMaxSmashableBodies = 128u;

// Default vertical hacks are permanently retired (0.0) under exact retail transforms.
inline constexpr double kRetiredShowroomGroundLift = 0.0;
inline constexpr double kRetiredRaceCarYOffset = 0.0;

inline void BasisRowsToQuatFm3(const float rx[3], const float ry[3], const float rz[3],
                               float out_q[4]) {
  const float r00 = rx[0], r01 = ry[0], r02 = rz[0];
  const float r10 = rx[1], r11 = ry[1], r12 = rz[1];
  const float r20 = rx[2], r21 = ry[2], r22 = rz[2];
  const float trace = r00 + r11 + r22;
  if (trace > 0.0f) {
    const float s = std::sqrt(trace + 1.0f) * 2.0f;
    out_q[3] = 0.25f * s;
    out_q[0] = (r21 - r12) / s;
    out_q[1] = (r02 - r20) / s;
    out_q[2] = (r10 - r01) / s;
  } else if (r00 > r11 && r00 > r22) {
    const float s = std::sqrt(std::max(1.0f + r00 - r11 - r22, 1e-8f)) * 2.0f;
    out_q[3] = (r21 - r12) / s;
    out_q[0] = 0.25f * s;
    out_q[1] = (r01 + r10) / s;
    out_q[2] = (r02 + r20) / s;
  } else if (r11 > r22) {
    const float s = std::sqrt(std::max(1.0f + r11 - r00 - r22, 1e-8f)) * 2.0f;
    out_q[3] = (r02 - r20) / s;
    out_q[0] = (r01 + r10) / s;
    out_q[1] = 0.25f * s;
    out_q[2] = (r12 + r21) / s;
  } else {
    const float s = std::sqrt(std::max(1.0f + r22 - r00 - r11, 1e-8f)) * 2.0f;
    out_q[3] = (r10 - r01) / s;
    out_q[0] = (r02 + r20) / s;
    out_q[1] = (r12 + r21) / s;
    out_q[2] = 0.25f * s;
  }
  const float len = std::sqrt(out_q[0] * out_q[0] + out_q[1] * out_q[1] +
                              out_q[2] * out_q[2] + out_q[3] * out_q[3]);
  if (len > 1e-6f) {
    for (int i = 0; i < 4; ++i) out_q[i] /= len;
  } else {
    out_q[0] = out_q[1] = out_q[2] = 0.0f;
    out_q[3] = 1.0f;
  }
}

// Exact FM3 race car .carbin model origin transform (verified in sub_82741F78 ->
// sub_822068B8 -> sub_82202020 -> sub_82202078):
//   world_origin = pos_CG + local.x * rx_raw + local.y * ry_raw + local.z * rz_raw
// Sets out_exact_chassis_transform = 1u so shift-engine does NOT apply any
// synthetic wheel-radius/wheelbase chassis lift or offset.
inline bool ComputeFm3RaceChassisOrigin(const float pos_cg[3], const float rx_raw[3],
                                        const float ry_raw[3], const float rz_raw[3],
                                        const float local_origin_offset[3], bool negate_world_z,
                                        double extra_y_offset, double out_pos[3],
                                        float out_quat[4], uint8_t& out_exact_chassis_transform) {
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(pos_cg[i]) || !std::isfinite(rx_raw[i]) || !std::isfinite(ry_raw[i]) ||
        !std::isfinite(rz_raw[i]) || !std::isfinite(local_origin_offset[i])) {
      return false;
    }
  }
  const float local_len2 = local_origin_offset[0] * local_origin_offset[0] +
                           local_origin_offset[1] * local_origin_offset[1] +
                           local_origin_offset[2] * local_origin_offset[2];
  if (!std::isfinite(local_len2) || local_len2 > 100.0f) {
    return false;
  }

  // sub_82202078 computes row-vector rotation v * R_rows (x*rx + y*ry + z*rz),
  // and sub_82202020 adds pos_CG in raw FM3 world coordinates.
  const double ox_raw = double(pos_cg[0]) + double(local_origin_offset[0]) * double(rx_raw[0]) +
                        double(local_origin_offset[1]) * double(ry_raw[0]) +
                        double(local_origin_offset[2]) * double(rz_raw[0]);
  const double oy_raw = double(pos_cg[1]) + double(local_origin_offset[0]) * double(rx_raw[1]) +
                        double(local_origin_offset[1]) * double(ry_raw[1]) +
                        double(local_origin_offset[2]) * double(rz_raw[1]);
  const double oz_raw = double(pos_cg[2]) + double(local_origin_offset[0]) * double(rx_raw[2]) +
                        double(local_origin_offset[1]) * double(ry_raw[2]) +
                        double(local_origin_offset[2]) * double(rz_raw[2]);

  const float zsf = negate_world_z ? -1.0f : 1.0f;
  const double zs = negate_world_z ? -1.0 : 1.0;

  const float rx[3] = {rx_raw[0], rx_raw[1], rx_raw[2] * zsf};
  const float ry[3] = {ry_raw[0], ry_raw[1], ry_raw[2] * zsf};
  float rz[3] = {rz_raw[0], rz_raw[1], rz_raw[2] * zsf};
  if (negate_world_z) {
    // Flipping world Z mirrors handedness: negate local Z basis so det(R)=+1.
    rz[0] = -rz[0];
    rz[1] = -rz[1];
    rz[2] = -rz[2];
  }
  BasisRowsToQuatFm3(rx, ry, rz, out_quat);

  out_pos[0] = ox_raw + double(ry[0]) * extra_y_offset;
  out_pos[1] = oy_raw + double(ry[1]) * extra_y_offset;
  out_pos[2] = oz_raw * zs + double(ry[2]) * extra_y_offset;
  out_exact_chassis_transform = 1u;
  return true;
}

// Exact FM3 showroom ground-resting transform (verified in sub_8230E880 ->
// CCarPresentation::SetTransform at pres + 80, where M_4368 = diag(1,1,-1,1)
// flips row 2): feeds raw m[12..14] with ZERO ground-lift hack and
// exact_chassis_transform = 1u.
inline bool ComputeFm3ShowroomChassisTransform(const float m_pres80[16], bool negate_world_z,
                                               double out_pos[3], float out_quat[4],
                                               uint8_t& out_exact_chassis_transform) {
  for (int i = 0; i < 16; ++i) {
    if (!std::isfinite(m_pres80[i])) return false;
  }
  const float r0 = m_pres80[0] * m_pres80[0] + m_pres80[1] * m_pres80[1] + m_pres80[2] * m_pres80[2];
  const float r1 = m_pres80[4] * m_pres80[4] + m_pres80[5] * m_pres80[5] + m_pres80[6] * m_pres80[6];
  if (r0 < 0.25f || r0 > 4.0f || r1 < 0.25f || r1 > 4.0f) return false;

  const float zsf = negate_world_z ? -1.0f : 1.0f;
  const double zs = negate_world_z ? -1.0 : 1.0;

  const float rx[3] = {m_pres80[0], m_pres80[1], m_pres80[2] * zsf};
  const float ry[3] = {m_pres80[4], m_pres80[5], m_pres80[6] * zsf};
  float rz[3] = {m_pres80[8], m_pres80[9], m_pres80[10] * zsf};
  const float det = rx[0] * (ry[1] * rz[2] - ry[2] * rz[1]) -
                    rx[1] * (ry[0] * rz[2] - ry[2] * rz[0]) +
                    rx[2] * (ry[0] * rz[1] - ry[1] * rz[0]);
  if (det < 0.0f) {
    rz[0] = -rz[0];
    rz[1] = -rz[1];
    rz[2] = -rz[2];
  }
  BasisRowsToQuatFm3(rx, ry, rz, out_quat);

  // Zero ground-lift hack: sub_8230E880 already computed exact tire-grounded origin.
  out_pos[0] = double(m_pres80[12]);
  out_pos[1] = double(m_pres80[13]);
  out_pos[2] = double(m_pres80[14]) * zs;
  out_exact_chassis_transform = 1u;
  return true;
}

inline uint64_t ComputeHiddenWorldOidsHash(const uint32_t* sorted_oids, size_t count) {
  uint64_t h = kFnv1a64OffsetBasis;
  if (sorted_oids) {
    for (size_t i = 0; i < count; ++i) {
      h ^= uint64_t(sorted_oids[i]);
      h *= kFnv1a64Prime;
    }
  }
  h ^= (uint64_t(count) << 32);
  return h;
}

inline uint64_t FinalizeHiddenWorldOids(std::vector<uint32_t>& oids) {
  std::sort(oids.begin(), oids.end());
  oids.erase(std::unique(oids.begin(), oids.end()), oids.end());
  if (oids.size() > kMaxHiddenWorldOids) {
    oids.resize(kMaxHiddenWorldOids);
  }
  return ComputeHiddenWorldOidsHash(oids.data(), oids.size());
}

struct Fm3TrackPvsSnapshot {
  bool valid = false;
  uint64_t track_gen = 0u;
  uint64_t frame_seq = 0u;
  std::string ribbon_name;
  uint32_t total_instances = 0u;
  uint32_t visible_instances = 0u;
  uint32_t pvs_bitset_slot = 0u;
  bool pvs_bitset_active = false;
  std::array<int32_t, kTrackMaxActivePvsZones> active_zones{-1, -1, -1, -1, -1, -1};
  std::vector<uint32_t> pvs_hidden_oids;
};

// Reads FM3 CTrackPresentation's persistent PVS visibility state:
//   - track+1472: group active refcount vector (2B/group, +0 = s8 curr_ref > 0)
//   - track+1496: cell active refcount vector (3B/cell, +0 = s8 curr_ref > 0)
//   - track+1752: CPVSZone*[] cells (+32/+36 group IDs, +34/+40 direct instance IDs)
//   - track+1824: self-indexing u32[] CSR group -> instance ID table
// Any instance referenced by at least one PVS cell/group is PVS-managed and is
// hidden iff none of its referencing cells/groups have curr_ref > 0 (and its
// inst+160 queued/visible flag is not set). Unreferenced (always-visible)
// world instances are never hidden.
//
// Reader callbacks:
//   read_u32(addr, out_val) -> bool
//   read_u16(addr, out_val) -> bool
//   read_u8(addr, out_val)  -> bool
template <typename ReadU32Fn, typename ReadU16Fn, typename ReadU8Fn>
inline bool ExtractFm3TrackPvsState(uint32_t track_addr, ReadU32Fn&& read_u32,
                                    ReadU16Fn&& read_u16, ReadU8Fn&& read_u8,
                                    Fm3TrackPvsSnapshot& out) {
  out = {};
  if (!track_addr) return false;

  uint32_t vec_begin = 0u, vec_end = 0u;
  if (!read_u32(track_addr + kTrackInstancesVecBegin, vec_begin) ||
      !read_u32(track_addr + kTrackInstancesVecEnd, vec_end)) {
    return false;
  }
  if (!vec_begin || vec_end < vec_begin || ((vec_end - vec_begin) & 3u) != 0u) {
    return false;
  }
  const uint32_t count = (vec_end - vec_begin) >> 2;
  if (count == 0u || count > kTrackMaxInstances) {
    return false;
  }

  for (uint32_t z = 0u; z < kTrackMaxActivePvsZones; ++z) {
    uint32_t raw_z = 0xFFFFFFFFu;
    if (read_u32(track_addr + kTrackActivePvsZonesCurr + z * 4u, raw_z)) {
      out.active_zones[z] = static_cast<int32_t>(raw_z);
    }
  }

  uint32_t slot = 0u;
  if (read_u32(track_addr + kTrackVisibleBitsetSlot, slot)) {
    out.pvs_bitset_slot = slot & 1u;
  }

  // Read self-indexing CSR table (track+1824, vec at +16/+20 = track+1840/+1844).
  std::vector<uint32_t> csr;
  uint32_t csr_begin = 0u, csr_end = 0u;
  if (read_u32(track_addr + kTrackGroupCsrVecBegin, csr_begin) &&
      read_u32(track_addr + kTrackGroupCsrVecEnd, csr_end) && csr_begin != 0u &&
      csr_end > csr_begin && ((csr_end - csr_begin) & 3u) == 0u) {
    const uint32_t csr_len = (csr_end - csr_begin) >> 2;
    if (csr_len <= kTrackMaxCsrEntries) {
      csr.resize(csr_len);
      bool csr_ok = true;
      for (uint32_t i = 0u; i < csr_len; ++i) {
        if (!read_u32(csr_begin + i * 4u, csr[i])) {
          csr_ok = false;
          break;
        }
      }
      if (!csr_ok) csr.clear();
    }
  }

  std::vector<uint8_t> pvs_managed(count, 0u);
  std::vector<uint8_t> vis_flags(count, 0u);
  bool any_active_ref = false;

  auto expand_group = [&](uint32_t g, bool active) {
    if (g + 1u >= csr.size()) return;
    const uint32_t s = csr[g];
    const uint32_t e = csr[g + 1u];
    if (e < s || e > csr.size()) return;
    for (uint32_t k = s; k < e; ++k) {
      const uint32_t id = csr[k] & 0xFFFFu;
      if (id < count) {
        pvs_managed[id] = 1u;
        if (active) vis_flags[id] = 1u;
      }
    }
  };

  // 1. Group active refcounts (track+1472, 2B/group, +0 = s8 curr_ref).
  uint32_t grp_begin = 0u, grp_end = 0u;
  if (!csr.empty() && read_u32(track_addr + kTrackGroupStateVecBegin, grp_begin) &&
      read_u32(track_addr + kTrackGroupStateVecEnd, grp_end) && grp_begin != 0u &&
      grp_end > grp_begin && ((grp_end - grp_begin) % kTrackGroupStateStride) == 0u) {
    const uint32_t grp_count = (grp_end - grp_begin) / kTrackGroupStateStride;
    if (grp_count <= kTrackMaxPvsGroups) {
      for (uint32_t g = 0u; g < grp_count; ++g) {
        uint8_t raw_ref = 0u;
        if (!read_u8(grp_begin + g * kTrackGroupStateStride, raw_ref)) break;
        const bool active = static_cast<int8_t>(raw_ref) > 0;
        if (active) any_active_ref = true;
        expand_group(g, active);
      }
    }
  }

  // 2. Cell active refcounts (track+1496, 3B/cell, +0 = s8 curr_ref) + CPVSZone*[] (track+1752).
  uint32_t cell_st_begin = 0u, cell_st_end = 0u;
  uint32_t cells_begin = 0u, cells_end = 0u;
  if (read_u32(track_addr + kTrackCellStateVecBegin, cell_st_begin) &&
      read_u32(track_addr + kTrackCellStateVecEnd, cell_st_end) &&
      read_u32(track_addr + kTrackCellsVecBegin, cells_begin) &&
      read_u32(track_addr + kTrackCellsVecEnd, cells_end) && cell_st_begin != 0u &&
      cell_st_end > cell_st_begin && cells_begin != 0u && cells_end > cells_begin &&
      ((cell_st_end - cell_st_begin) % kTrackCellStateStride) == 0u &&
      ((cells_end - cells_begin) & 3u) == 0u) {
    const uint32_t st_count = (cell_st_end - cell_st_begin) / kTrackCellStateStride;
    const uint32_t ptr_count = (cells_end - cells_begin) >> 2;
    const uint32_t cell_count = std::min(st_count, ptr_count);
    if (cell_count <= kTrackMaxPvsCells) {
      for (uint32_t c = 0u; c < cell_count; ++c) {
        uint8_t raw_ref = 0u;
        uint32_t cell_ptr = 0u;
        if (!read_u8(cell_st_begin + c * kTrackCellStateStride, raw_ref) ||
            !read_u32(cells_begin + c * 4u, cell_ptr) || !cell_ptr) {
          continue;
        }
        const bool active = static_cast<int8_t>(raw_ref) > 0;
        if (active) any_active_ref = true;

        uint16_t direct_count = 0u;
        uint32_t direct_ptr = 0u;
        if (read_u16(cell_ptr + kPvsCellDirectCount, direct_count) && direct_count > 0u &&
            read_u32(cell_ptr + kPvsCellDirectsPtr, direct_ptr) && direct_ptr != 0u) {
          for (uint32_t i = 0u; i < direct_count; ++i) {
            uint16_t id = 0u;
            if (!read_u16(direct_ptr + i * 2u, id)) break;
            if (id < count) {
              pvs_managed[id] = 1u;
              if (active) vis_flags[id] = 1u;
            }
          }
        }

        uint16_t grp_id_count = 0u;
        uint32_t grp_ids_ptr = 0u;
        if (!csr.empty() && read_u16(cell_ptr + kPvsCellGroupCount, grp_id_count) &&
            grp_id_count > 0u && read_u32(cell_ptr + kPvsCellGroupsPtr, grp_ids_ptr) &&
            grp_ids_ptr != 0u) {
          for (uint32_t i = 0u; i < grp_id_count; ++i) {
            uint16_t gid = 0u;
            if (!read_u16(grp_ids_ptr + i * 2u, gid)) break;
            expand_group(gid, active);
          }
        }
      }
    }
  }

  // 3. Union active PVS zone direct objects (CPVSZone+84..+88, raw_id & 0x7FFF, verified in
  // sub_8284B668 -> sub_8278E440). Prevents prematurely hiding pit-lane bays or trackside
  // instances referenced directly by the active zone even if also listed in an inactive CSR group.
  uint32_t zones_begin = 0u, zones_end = 0u;
  if (read_u32(track_addr + kTrackPvsZonesVecBegin, zones_begin) &&
      read_u32(track_addr + kTrackPvsZonesVecEnd, zones_end) && zones_begin != 0u &&
      zones_end > zones_begin && ((zones_end - zones_begin) % kTrackPvsZoneStride) == 0u) {
    const uint32_t zone_count = (zones_end - zones_begin) / kTrackPvsZoneStride;
    if (zone_count <= kTrackMaxPvsZones) {
      for (uint32_t z = 0u; z < kTrackMaxActivePvsZones; ++z) {
        const int32_t zid = out.active_zones[z];
        if (zid < 0) break;
        if (static_cast<uint32_t>(zid) >= zone_count) continue;
        const uint32_t zone_ptr = zones_begin + static_cast<uint32_t>(zid) * kTrackPvsZoneStride;
        uint32_t dir_begin = 0u, dir_end = 0u;
        if (!read_u32(zone_ptr + kPvsZoneDirectIdsBegin, dir_begin) ||
            !read_u32(zone_ptr + kPvsZoneDirectIdsEnd, dir_end) || !dir_begin ||
            dir_end <= dir_begin || ((dir_end - dir_begin) & 1u) != 0u) {
          continue;
        }
        const uint32_t dir_count = std::min<uint32_t>((dir_end - dir_begin) >> 1, count);
        for (uint32_t i = 0u; i < dir_count; ++i) {
          uint16_t raw_id = 0u;
          if (!read_u16(dir_begin + i * 2u, raw_id)) break;
          const uint32_t id = static_cast<uint32_t>(raw_id & 0x7FFFu);
          if (id < count) {
            vis_flags[id] = 1u;
            any_active_ref = true;
          }
        }
      }
    }
  }

  // 4. Union unconditional secondary/global track instances [base_count .. base_count+extra_count-1]
  // rendered outside the PVS zone loop whenever *(track+2305) == 0 (verified sub_8284B668:481-558).
  uint8_t suppress_secondary = 0u;
  uint32_t prim_b = 0u, prim_e = 0u, sec_b = 0u, sec_e = 0u;
  if (read_u8(track_addr + kTrackSuppressSecondaryFlag, suppress_secondary) &&
      suppress_secondary == 0u &&
      read_u32(track_addr + kTrackPrimaryBoundsBegin, prim_b) &&
      read_u32(track_addr + kTrackPrimaryBoundsEnd, prim_e) &&
      read_u32(track_addr + kTrackSecondaryBoundsBegin, sec_b) &&
      read_u32(track_addr + kTrackSecondaryBoundsEnd, sec_e) &&
      prim_e >= prim_b && sec_e > sec_b) {
    const uint32_t base_count = (prim_e - prim_b) / kTrackBoundsEntryStride;
    const uint32_t extra_count = (sec_e - sec_b) / kTrackBoundsEntryStride;
    if (base_count < count && extra_count > 0u) {
      const uint32_t end_id = std::min<uint32_t>(count, base_count + extra_count);
      for (uint32_t id = base_count; id < end_id; ++id) {
        vis_flags[id] = 1u;
      }
    }
  }

  // 5. Union any instance with inst+160 bit 0 set (never hides a live-queued object).
  for (uint32_t id = 0u; id < count; ++id) {
    if (vis_flags[id] != 0u) continue;
    uint32_t inst_ptr = 0u;
    uint16_t inst_flags = 0u;
    if (read_u32(vec_begin + id * 4u, inst_ptr) && inst_ptr != 0u &&
        read_u16(inst_ptr + kTrackInstFlags, inst_flags) &&
        ((inst_flags & kTrackInstFlagVisible) != 0u)) {
      vis_flags[id] = 1u;
    }
  }

  out.total_instances = count;
  out.pvs_bitset_active = any_active_ref;
  if (any_active_ref) {
    uint32_t hidden_count = 0u;
    for (uint32_t id = 0u; id < count; ++id) {
      if (pvs_managed[id] != 0u && vis_flags[id] == 0u) {
        out.pvs_hidden_oids.push_back(id);
        ++hidden_count;
      }
    }
    out.visible_instances = count - hidden_count;
  } else {
    // Unpopulated PVS refcounts (e.g. UITrack showroom with 0 zones or pre-init frame):
    // do not hide the entire world; report all instances visible until PVS activates.
    out.visible_instances = count;
  }
  out.valid = true;
  return true;
}

// Extracts disturbed dynamic trackside props (co_brakemarker*.bin, tire walls,
// track barriers/cones) from FM3 CRaceSession+132 (CWorldCollObjMan):
// - Every CWorldCollObj (vtbl 0x82001260) with disturbed_flag (+244) != 0 emits
//   its exact FPVS 0x18 track_obj_id (+240) into out_disturbed_oids.
// - Its CCollObj (icoll - 2400) live pose (+16 pos, +32..79 3x4 basis) is
//   emitted into out_smashables so native physics/debris tracks the guest body.
template <typename ReadU32Fn, typename ReadU8Fn, typename ReadF32Fn>
inline bool ExtractFm3WorldCollObjState(uint32_t race_session_addr, bool negate_world_z,
                                        ReadU32Fn&& read_u32, ReadU8Fn&& read_u8,
                                        ReadF32Fn&& read_f32,
                                        std::vector<uint32_t>& out_disturbed_oids,
                                        std::vector<ShiftSmashableBodyState>& out_smashables,
                                        uint32_t* out_total_coll_objs = nullptr) {
  out_disturbed_oids.clear();
  out_smashables.clear();
  if (out_total_coll_objs) *out_total_coll_objs = 0u;
  if (!race_session_addr) return false;

  uint32_t man_addr = 0u;
  if (!read_u32(race_session_addr + kRaceSessionWorldCollObjMan, man_addr) || !man_addr) {
    return false;
  }
  uint32_t objs_begin = 0u, objs_end = 0u;
  if (!read_u32(man_addr + kWorldCollManObjsBegin, objs_begin) ||
      !read_u32(man_addr + kWorldCollManObjsEnd, objs_end)) {
    return false;
  }
  if (!objs_begin || objs_end < objs_begin || ((objs_end - objs_begin) & 3u) != 0u) {
    return false;
  }
  const uint32_t count = (objs_end - objs_begin) >> 2;
  if (count > kWorldCollMaxObjs) {
    return false;
  }
  if (out_total_coll_objs) *out_total_coll_objs = count;

  const float zsf = negate_world_z ? -1.0f : 1.0f;
  for (uint32_t i = 0u; i < count; ++i) {
    uint32_t obj_addr = 0u;
    if (!read_u32(objs_begin + i * 4u, obj_addr) || !obj_addr) continue;

    uint32_t vtbl = 0u;
    if (!read_u32(obj_addr, vtbl) || vtbl != kWorldCollObjVtable) continue;

    uint8_t disturbed = 0u;
    if (!read_u8(obj_addr + kWorldCollObjDisturbed, disturbed) || disturbed == 0u) continue;

    uint32_t track_obj_id = 0u;
    if (!read_u32(obj_addr + kWorldCollObjTrackObjId, track_obj_id)) continue;
    if (track_obj_id < kTrackMaxInstances) {
      out_disturbed_oids.push_back(track_obj_id);
    }

    if (out_smashables.size() >= kMaxSmashableBodies) continue;

    uint32_t icoll = 0u;
    if (!read_u32(obj_addr + kWorldCollObjIColl, icoll) || icoll <= kCollObjDeltaFromIColl) {
      continue;
    }
    const uint32_t coll_obj = icoll - kCollObjDeltaFromIColl;
    float pos[3]{};
    float rx[3]{}, ry[3]{}, rz[3]{};
    bool pose_ok =
        read_f32(coll_obj + kCollObjPos + 0u, pos[0]) &&
        read_f32(coll_obj + kCollObjPos + 4u, pos[1]) &&
        read_f32(coll_obj + kCollObjPos + 8u, pos[2]) &&
        read_f32(coll_obj + kCollObjBasisRx + 0u, rx[0]) &&
        read_f32(coll_obj + kCollObjBasisRx + 4u, rx[1]) &&
        read_f32(coll_obj + kCollObjBasisRx + 8u, rx[2]) &&
        read_f32(coll_obj + kCollObjBasisRy + 0u, ry[0]) &&
        read_f32(coll_obj + kCollObjBasisRy + 4u, ry[1]) &&
        read_f32(coll_obj + kCollObjBasisRy + 8u, ry[2]) &&
        read_f32(coll_obj + kCollObjBasisRz + 0u, rz[0]) &&
        read_f32(coll_obj + kCollObjBasisRz + 4u, rz[1]) &&
        read_f32(coll_obj + kCollObjBasisRz + 8u, rz[2]);
    if (!pose_ok || !std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2])) {
      continue;
    }

    uint8_t is_sleeping = 1u;
    (void)read_u8(icoll + kICollObjIsSleeping, is_sleeping);

    pos[2] *= zsf;
    rx[2] *= zsf;
    ry[2] *= zsf;
    rz[2] *= zsf;
    if (negate_world_z) {
      rz[0] = -rz[0];
      rz[1] = -rz[1];
      rz[2] = -rz[2];
    }

    ShiftSmashableBodyState sb{};
    sb.slot_id = i;
    sb.global_index = static_cast<int32_t>(track_obj_id);
    sb.child_index = -1;
    sb.render_model_member = -1;
    sb.pos[0] = pos[0];
    sb.pos[1] = pos[1];
    sb.pos[2] = pos[2];
    BasisRowsToQuatFm3(rx, ry, rz, sb.quat);
    sb.origin_pos[0] = pos[0];
    sb.origin_pos[1] = pos[1];
    sb.origin_pos[2] = pos[2];
    sb.hide_radius = 0.0f;  // Static prop hidden by exact OID, never spatial sphere!
    sb.surface_type_index = -1;
    sb.newly_broken = (is_sleeping == 0u) ? 1u : 0u;
    sb.is_persistent = 0u;
    out_smashables.push_back(sb);
  }
  return true;
}

// Thread-safe store for main-view CTrackPresentation PVS snapshots, guarded by
// BOTH track_gen AND ribbon_name + frame staleness so OIDs never leak across
// track loads or alternate ribbon switches.
class Fm3WorldOidsStore {
 public:
  void Publish(Fm3TrackPvsSnapshot snap) {
    std::lock_guard<std::mutex> lock(mtx_);
    latest_ = std::move(snap);
  }

  void Reset() {
    std::lock_guard<std::mutex> lock(mtx_);
    latest_ = {};
  }

  bool SnapshotForFrame(uint64_t expected_track_gen, const std::string& expected_ribbon,
                        uint64_t current_frame_seq, Fm3TrackPvsSnapshot& out) const {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!latest_.valid) return false;
    if (latest_.track_gen != expected_track_gen) return false;
    if (!expected_ribbon.empty() && latest_.ribbon_name != expected_ribbon) return false;
    if (current_frame_seq > latest_.frame_seq + 30u) return false;
    out = latest_;
    return true;
  }

 private:
  mutable std::mutex mtx_;
  Fm3TrackPvsSnapshot latest_{};
};

}  // namespace fm3_world_oids
}  // namespace cobalt::native_renderer::forzatech_bridge
