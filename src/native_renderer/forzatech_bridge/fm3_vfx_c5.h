#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

#include <shift/forzatech_render_api.h>

namespace cobalt::native_renderer::forzatech_bridge {

// Verified FM3 Ultimate Collection (v0.0.0.8, 4D53084D) Slice C5 layouts:
//   - Grandstand crowds: CCrowdPresentation@Presentation_R1 (CPresentation + 80, vtbl 0x82104D50)
//   - Trackside animated models: CAnimatedModelPresentation@Presentation_Unified
//     (CPresentation + 108 -> vec +120..+124, vtbl 0x821697D4)
//   - Particles: CParticlePresentation@Presentation_Unified (CPresentation + 132, vtbl 0x8216983C)
//     embedding CParticleSystem_Glass (+372), _Smoke (+476), _Sparks (+596)
//   - Skidmarks: CSkidMarks static global (0x82C23910) 28B VB + 16000-index quad ring
//   - Driving line: CRaceLineRenderData* (0x82C23284 -> +0 CAILine*) +
//     CPresentationRaceLine* (0x82C23288 / view + 460)
// Every address, offset, and equation was traced directly in
// .local/generated/default/cobalt_shift_recomp.*.cpp.
namespace fm3_vfx_c5 {

// CPresentationView / CPresentation root offsets (sub_8283A220 / sub_82804AA0):
inline constexpr uint32_t kViewPresPtr = 4u;             // CPresentation*
inline constexpr uint32_t kViewRaceLinePtr = 460u;       // CPresentationRaceLine*
inline constexpr uint32_t kPresCrowdPtr = 80u;           // CCrowdPresentation*
inline constexpr uint32_t kPresAnimVecBegin = 120u;      // std::vector<CAnimatedModelPresentation*> begin
inline constexpr uint32_t kPresAnimVecEnd = 124u;        // std::vector<CAnimatedModelPresentation*> end
inline constexpr uint32_t kPresParticlePtr = 132u;       // CParticlePresentation*

// CCrowdPresentation@Presentation_R1 (sub_82888B60 / sub_82888F30 / sub_82AFC178 / sub_82AFC230):
inline constexpr uint32_t kCrowdVtable = 0x82104D50u;
inline constexpr uint32_t kCrowdDensityRatio = 304u;     // f32 [0..1]
inline constexpr uint32_t kCrowdExcitementRatio = 308u;  // f32
inline constexpr uint32_t kCrowdAnimTick = 316u;         // i32
inline constexpr uint32_t kCrowdClustersBegin = 560u;    // +548 + 12 (52B entries)
inline constexpr uint32_t kCrowdClustersEnd = 564u;      // +548 + 16
inline constexpr uint32_t kCrowdClusterStride = 52u;
inline constexpr uint32_t kCrowdClusterCenter = 24u;     // f32[3]
inline constexpr uint32_t kCrowdClusterFirst = 44u;      // u32
inline constexpr uint32_t kCrowdClusterCount = 48u;      // u32
inline constexpr uint32_t kCrowdSpecsBegin = 608u;       // +596 + 12 (16B entries)
inline constexpr uint32_t kCrowdSpecsEnd = 612u;         // +596 + 16
inline constexpr uint32_t kCrowdSpecStride = 16u;
inline constexpr uint32_t kCrowdMaxClusters = 4096u;
inline constexpr uint32_t kCrowdMaxSpectators = 16384u;
inline constexpr uint32_t kCrowdMaxVectorEntries = 65536u;

// CAnimatedModelPresentation@Presentation_Unified (sub_82AF16C0 / sub_82AF15A8 / sub_82851820 / sub_82819160):
inline constexpr uint32_t kAnimModelVtable = 0x821697D4u;      // derived (sub_82AEF130)
inline constexpr uint32_t kAnimModelBaseVtable = 0x8216990Cu;  // base (sub_82AF16C0)
inline constexpr uint32_t kAnimModelResourcePtr = 128u;        // controller(+32) + 96
inline constexpr uint32_t kAnimModelVisibleFlag = 208u;        // controller(+32) + 176 (u8)
inline constexpr uint32_t kAnimModelWorldMatrix = 240u;        // float[16] row-major
inline constexpr uint32_t kAnimModelMaxObjects = 256u;

// CParticlePresentation (Presentation_R1 live: sub_82877AB0 / sub_8288A1D8;
// Presentation_Unified: sub_82AEF310 / sub_82AF99B0).
// Retail FM3 UC v0.0.0.8 runs CParticleSystemNew (+16) because sub_8225E900 sets
// *(u8*)(GameConfig+2535)=1 -> CPresentation+5712=1 -> CParticlePresentation+368=1,
// and Presentation_Unified::Render (sub_82AF9848) unconditionally renders +16.
// Classic FM2 arrays (+372 Glass, +476 Smoke, +596 Sparks) are inactive unless +368==0.
inline constexpr uint32_t kParticlePresR1DerivedVtable = 0x8200170Cu;      // live FM3 Presentation_R1
inline constexpr uint32_t kParticlePresR1BaseVtable = 0x821058ACu;         // Presentation_R1 base
inline constexpr uint32_t kParticlePresUnifiedDerivedVtable = 0x8216983Cu; // Presentation_Unified derived
inline constexpr uint32_t kParticlePresVtable = 0x82169A7Cu;               // Presentation_Unified base

inline bool IsFm3AnimModelVtable(uint32_t vtbl) {
  return vtbl == kAnimModelVtable || vtbl == kAnimModelBaseVtable;
}

inline bool IsFm3ParticlePresVtable(uint32_t vtbl) {
  return vtbl == kParticlePresR1DerivedVtable || vtbl == kParticlePresR1BaseVtable ||
         vtbl == kParticlePresUnifiedDerivedVtable || vtbl == kParticlePresVtable;
}

// Active retail CParticleSystemNew layout (sub_8288A140 / sub_827DE058 / sub_827DFE70 /
// sub_827E3EB0 / sub_827E2988 / sub_822BF6F8):
inline constexpr uint32_t kParticleSysNewOffset = 16u;          // embedded CParticleSystemNew (no vtable at +0)
inline constexpr uint32_t kParticleUseNewFlag = 368u;           // u8 use_new_particles (1 in retail FM3)
inline constexpr uint32_t kParticleSysNewTreeHead = 24u;        // Dinkumware std::map _Myhead sentinel
inline constexpr uint32_t kParticleSysNewTreeSize = 28u;        // std::map _Mysize
inline constexpr uint32_t kParticleNodeLeft = 0u;               // RB-tree node _Left
inline constexpr uint32_t kParticleNodeParent = 4u;             // RB-tree node _Parent
inline constexpr uint32_t kParticleNodeRight = 8u;              // RB-tree node _Right
inline constexpr uint32_t kParticleNodeKeyStr = 12u;            // 28B MSVC SSO std::string (XML file stem)
inline constexpr uint32_t kParticleNodeEmitterPtr = 40u;        // CParticleEmitter*
inline constexpr uint32_t kParticleNodeIsNil = 45u;             // u8 _Isnil (1 for sentinel/nil)
inline constexpr uint32_t kParticleEmitterRendererPtr = 44u;    // IParticleRenderer*
inline constexpr uint32_t kParticleEmitterRingData = 48u;       // SParticleNew* (stride 80B)
inline constexpr uint32_t kParticleEmitterRingHead = 52u;       // u32 ring head index
inline constexpr uint32_t kParticleEmitterRingCap = 56u;        // u32 ring capacity
inline constexpr uint32_t kParticleEmitterRingCount = 60u;      // u32 active particle count
inline constexpr uint32_t kParticleEmitterNameStr = 92u;        // 28B MSVC SSO std::string (XML file stem)
inline constexpr uint32_t kParticleStdRendererVtable = 0x820FBCD8u;   // CStandardParticleRenderer
inline constexpr uint32_t kParticleLineRendererVtable = 0x820FBA44u;  // CLineParticleRenderer
inline constexpr uint32_t kParticleNewStride = 80u;             // sizeof(SParticleNew)
inline constexpr uint32_t kParticleNewVelF16 = 32u;             // 4x fp16 velocity (m/s)
inline constexpr uint32_t kParticleNewLifeF16 = 56u;            // fp16 total lifetime (s)
inline constexpr uint32_t kParticleNewRemLifeF16 = 58u;         // fp16 remaining lifetime (s)
inline constexpr uint32_t kParticleNewSizeF16 = 60u;            // fp16 half-extent radius (m)
inline constexpr uint32_t kParticleNewAngleF16 = 64u;           // fp16 2D rotation (rad)
inline constexpr uint32_t kParticleNewAlive = 68u;              // u8 alive flag
inline constexpr uint32_t kParticleNewLodFade = 70u;            // u8 voxel overdraw fade (0=culled)
inline constexpr uint32_t kParticleVoxelCullFlagAddr = 0x82C88CBCu;   // *(u8*)(0x82C88CB8 + 4) global voxel cull
inline constexpr uint32_t kParticleMaxEmitters = 128u;

// Legacy FM2 classic arrays (only active when Presentation_R1 +368 == 0):
inline constexpr uint32_t kParticleGlassOffset = 372u;   // CParticleSystem_Glass (vtbl 0x82107588, stride 176B)
inline constexpr uint32_t kParticleSmokeOffset = 476u;   // CParticleSystem_Smoke (vtbl 0x821075AC, stride 96B)
inline constexpr uint32_t kParticleSparksOffset = 596u;  // CParticleSystem_Sparks (vtbl 0x821075D0, stride 96B)
inline constexpr uint32_t kParticleGlassVtable = 0x82107588u;
inline constexpr uint32_t kParticleSmokeVtable = 0x821075ACu;
inline constexpr uint32_t kParticleSparksVtable = 0x821075D0u;
inline constexpr uint32_t kParticleSysArrayPtr = 4u;
inline constexpr uint32_t kParticleSysLiveCount = 32u;
inline constexpr uint32_t kParticleGlassStride = 176u;
inline constexpr uint32_t kParticleSmokeStride = 96u;
inline constexpr uint32_t kParticleSparksStride = 96u;
inline constexpr uint32_t kParticleMaxPerSystem = 2048u;
inline constexpr uint32_t kParticleMaxTotal = 4096u;

// CSkidMarks static global (sub_82218A88 / sub_82218840 / sub_822C1E28):
inline constexpr uint32_t kSkidMarksGlobal = 0x82C23910u;
inline constexpr uint32_t kSkidVbPtr = 3992u;            // 9000 * 28B vertices
inline constexpr uint32_t kSkidIbPtr = 4008u;            // 16000 * u16 indices (4000 quads)
inline constexpr uint32_t kSkidUsedQuads = 68044u;       // 0x109CC u32
inline constexpr uint32_t kSkidIbRead = 80300u;          // 0x139AC u32 (0..15999, %4==0)
inline constexpr uint32_t kSkidIbWrite = 80304u;         // 0x139B0 u32 (0..15999, %4==0)
inline constexpr uint32_t kSkidMaxVertices = 9000u;
inline constexpr uint32_t kSkidVertexStride = 28u;
inline constexpr uint32_t kSkidMaxIndices = 16000u;
inline constexpr uint32_t kSkidMaxQuads = 4000u;
inline constexpr float kSkidMaxEdgeM = 10.0f;

// Driving Line (sub_822A2E20):
inline constexpr uint32_t kRaceLineRenderDataGlobal = 0x82C23284u;  // CRaceLineRenderData* -> *(+0) CAILine*
inline constexpr uint32_t kRaceLineActiveGlobal = 0x82C23288u;      // CPresentationRaceLine*
inline constexpr uint32_t kAiLineNumWaypoints = 8u;
inline constexpr uint32_t kAiLineXBase = 52u;
inline constexpr uint32_t kAiLineZBase = 76u;
inline constexpr uint32_t kAiLineYBase = 100u;
inline constexpr uint32_t kAiLineXDir = 124u;
inline constexpr uint32_t kAiLineZDir = 148u;
inline constexpr uint32_t kAiLineYDir = 172u;
inline constexpr uint32_t kAiLineLatT = 292u;
inline constexpr uint32_t kAiLineMaxWaypoints = 65536u;
inline constexpr uint32_t kRaceLineBrakingLut = 4u;
inline constexpr uint32_t kRaceLineMaxSpeed = 8u;
inline constexpr uint32_t kRaceLineMinSpeed = 12u;
inline constexpr uint32_t kRaceLineCarSpeed = 16u;
inline constexpr uint32_t kRaceLineLatOffset = 20u;
inline constexpr uint32_t kRaceLineWpFrac = 24u;
inline constexpr uint32_t kRaceLineCurWpIdx = 28u;
inline constexpr uint32_t kRaceLineVisMode = 32u;  // 0=Off, 1=Full, 2=Braking Only
inline constexpr uint32_t kRaceLineSegmentCount = 54u;
inline constexpr float kRaceLineHoverM = 0.05f;       // 0x82000D1C (0x3FA99999A0000000)
inline constexpr float kRaceLineHalfWidthM = 0.6f;    // 0x820061D4 (0x3FE3333340000000)

inline constexpr float kMaxWorldCoordM = 100000.0f;
inline constexpr uint64_t kFnv1aOffset = 14695981039346656037ull;
inline constexpr uint64_t kFnv1aPrime = 1099511628211ull;

inline bool IsPlausibleGuestPtr(uint32_t ptr) {
  return ptr >= 0x00010000u && ptr < 0xE0000000u;
}

inline uint64_t HashBytesFnv1a(uint64_t h, const void* data, size_t n) {
  const auto* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0u; i < n; ++i) {
    h ^= uint64_t(p[i]);
    h *= kFnv1aPrime;
  }
  return h;
}

// IEEE-754 binary16 (half-float) decoder matching Xbox 360 vupkd3d128 v,v,20
// used by sub_82AFC178 / sub_82AFC230 for crowd offsets & yaw.
// Returns false if the half-float encodes NaN or Infinity.
inline bool HalfToFloat(uint16_t h, float& out) {
  const uint32_t sign = (uint32_t(h) & 0x8000u) << 16u;
  const uint32_t exp = (uint32_t(h) >> 10u) & 0x1Fu;
  const uint32_t mant = uint32_t(h) & 0x03FFu;
  if (exp == 0x1Fu) {
    out = 0.0f;
    return false;  // Inf or NaN
  }
  uint32_t bits = 0u;
  if (exp == 0u) {
    if (mant == 0u) {
      bits = sign;
    } else {
      // Subnormal: normalize mantissa.
      uint32_t m = mant;
      int32_t e = -14;
      while ((m & 0x0400u) == 0u) {
        m <<= 1u;
        --e;
      }
      m &= 0x03FFu;
      bits = sign | (uint32_t(e + 127) << 23u) | (m << 13u);
    }
  } else {
    bits = sign | ((exp + 112u) << 23u) | (mant << 13u);
  }
  std::memcpy(&out, &bits, sizeof(out));
  return std::isfinite(out);
}

// Atomic store for main-view CPresentation* & CPresentationView* observed in sub_82AF4AA8.
// Invalidated on every track switch so stale guest pointers are never dereferenced.
class Fm3PresentationPtrStore {
 public:
  void InvalidateForTrackSwitch(uint64_t new_track_gen) {
    std::lock_guard<std::mutex> lock(mtx_);
    pres_addr_ = 0u;
    view_addr_ = 0u;
    track_gen_ = new_track_gen;
    frame_seq_ = 0u;
    valid_ = false;
  }

  void PublishMainView(uint32_t pres_addr, uint32_t view_addr, uint64_t track_gen, uint64_t frame_seq) {
    if (!IsPlausibleGuestPtr(pres_addr) || !IsPlausibleGuestPtr(view_addr)) return;
    std::lock_guard<std::mutex> lock(mtx_);
    pres_addr_ = pres_addr;
    view_addr_ = view_addr;
    track_gen_ = track_gen;
    frame_seq_ = frame_seq;
    valid_ = true;
  }

  bool SnapshotForFrame(uint64_t expected_track_gen, uint64_t cur_frame_seq,
                        uint32_t& out_pres_addr, uint32_t& out_view_addr,
                        uint64_t max_age_frames = 30u) const {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!valid_ || track_gen_ != expected_track_gen) return false;
    if (cur_frame_seq > frame_seq_ + max_age_frames) return false;
    out_pres_addr = pres_addr_;
    out_view_addr = view_addr_;
    return true;
  }

 private:
  mutable std::mutex mtx_;
  uint32_t pres_addr_ = 0u;
  uint32_t view_addr_ = 0u;
  uint64_t track_gen_ = 0u;
  uint64_t frame_seq_ = 0u;
  bool valid_ = false;
};

// 1. Grandstand Crowds: CCrowdPresentation@Presentation_R1 (pres + 80, vtbl 0x82104D50).
template <typename ReadU32Fn, typename ReadU16Fn, typename ReadU8Fn, typename ReadF32Fn>
inline bool ReadFm3Crowds(uint32_t pres_addr, bool neg_z,
                          ReadU32Fn&& read_u32, ReadU16Fn&& read_u16,
                          ReadU8Fn&& read_u8, ReadF32Fn&& read_f32,
                          std::vector<ShiftCrowdSpectatorState>& out_specs,
                          uint64_t& out_hash) {
  out_specs.clear();
  out_hash = 0u;
  if (!IsPlausibleGuestPtr(pres_addr)) return false;

  uint32_t crowd_ptr = 0u;
  if (!read_u32(pres_addr + kPresCrowdPtr, crowd_ptr) || !IsPlausibleGuestPtr(crowd_ptr)) {
    return false;
  }
  uint32_t vtbl = 0u;
  if (!read_u32(crowd_ptr, vtbl) || vtbl != kCrowdVtable) {
    return false;
  }

  float density_ratio = 1.0f;
  if (!read_f32(crowd_ptr + kCrowdDensityRatio, density_ratio) || !std::isfinite(density_ratio)) {
    density_ratio = 1.0f;
  }
  density_ratio = std::clamp(density_ratio, 0.0f, 1.0f);

  uint32_t cl_begin = 0u, cl_end = 0u, sp_begin = 0u, sp_end = 0u;
  if (!read_u32(crowd_ptr + kCrowdClustersBegin, cl_begin) ||
      !read_u32(crowd_ptr + kCrowdClustersEnd, cl_end) ||
      !read_u32(crowd_ptr + kCrowdSpecsBegin, sp_begin) ||
      !read_u32(crowd_ptr + kCrowdSpecsEnd, sp_end)) {
    return false;
  }

  if (cl_end < cl_begin || sp_end < sp_begin) return false;
  const uint32_t cl_bytes = cl_end - cl_begin;
  const uint32_t sp_bytes = sp_end - sp_begin;
  if ((cl_bytes % kCrowdClusterStride) != 0u || (sp_bytes % kCrowdSpecStride) != 0u) {
    return false;
  }
  const uint32_t cl_count = cl_bytes / kCrowdClusterStride;
  const uint32_t sp_total = sp_bytes / kCrowdSpecStride;
  if (cl_count > kCrowdMaxClusters || sp_total > kCrowdMaxVectorEntries) {
    return false;
  }
  if (cl_count == 0u || sp_total == 0u || density_ratio <= 0.0f) {
    out_hash = kFnv1aOffset;
    return true;
  }
  if (!IsPlausibleGuestPtr(cl_begin) || !IsPlausibleGuestPtr(sp_begin)) {
    return false;
  }

  // FM3 .crowd / CCrowdPresentation coordinates are authored in Track Render Space
  // (Z negated relative to CPhysicsBody / CAILine / shift-engine world space, matching
  // CCarPresentation + 4368 = diag(1, 1, -1, 1); verified on crownjewel_track_01.crowd:
  // cluster center z=+640.4 vs car z=-657.4 -> 21.9m after Z negation).
  const float zsf = neg_z ? 1.0f : -1.0f;
  out_specs.reserve(std::min<uint32_t>(sp_total, kCrowdMaxSpectators));

  for (uint32_t ci = 0u; ci < cl_count && out_specs.size() < kCrowdMaxSpectators; ++ci) {
    const uint32_t caddr = cl_begin + ci * kCrowdClusterStride;
    float cx = 0.0f, cy = 0.0f, cz = 0.0f;
    uint32_t first = 0u, count = 0u;
    if (!read_f32(caddr + kCrowdClusterCenter + 0u, cx) ||
        !read_f32(caddr + kCrowdClusterCenter + 4u, cy) ||
        !read_f32(caddr + kCrowdClusterCenter + 8u, cz) ||
        !read_u32(caddr + kCrowdClusterFirst, first) ||
        !read_u32(caddr + kCrowdClusterCount, count)) {
      continue;
    }
    if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(cz) ||
        std::fabs(cx) > kMaxWorldCoordM || std::fabs(cy) > kMaxWorldCoordM ||
        std::fabs(cz) > kMaxWorldCoordM) {
      continue;
    }
    if (count == 0u || first >= sp_total) continue;
    uint32_t active = static_cast<uint32_t>(float(count) * density_ratio);
    if (active == 0u) active = 1u;
    if (active > count) active = count;
    if (uint64_t(first) + uint64_t(active) > uint64_t(sp_total)) continue;

    for (uint32_t si = 0u; si < active && out_specs.size() < kCrowdMaxSpectators; ++si) {
      const uint32_t saddr = sp_begin + (first + si) * kCrowdSpecStride;
      uint8_t b0 = 0u, b1 = 0u, b2 = 0u;
      uint16_t dx_h = 0u, dy_h = 0u, dz_h = 0u, yaw_h = 0u;
      if (!read_u8(saddr + 0u, b0) || !read_u8(saddr + 1u, b1) || !read_u8(saddr + 2u, b2) ||
          !read_u16(saddr + 8u, dx_h) || !read_u16(saddr + 10u, dy_h) ||
          !read_u16(saddr + 12u, dz_h) || !read_u16(saddr + 14u, yaw_h)) {
        continue;
      }
      float dx = 0.0f, dy = 0.0f, dz = 0.0f, yaw = 0.0f;
      if (!HalfToFloat(dx_h, dx) || !HalfToFloat(dy_h, dy) ||
          !HalfToFloat(dz_h, dz) || !HalfToFloat(yaw_h, yaw)) {
        continue;
      }
      const float px = cx + dx;
      const float py = cy + dy;
      const float pz = (cz + dz) * zsf;
      if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz)) continue;

      ShiftCrowdSpectatorState dst{};
      dst.pos[0] = px;
      dst.pos[1] = py;
      dst.pos[2] = pz;
      dst.yaw_rad = (zsf < 0.0f) ? -yaw : yaw;
      dst.scale = 1.0f;
      dst.crowd_class = static_cast<uint8_t>(b0 & 0x0Fu);
      dst.model_seed = b1;
      dst.flags = 0u;
      dst.lm_rgb[0] = b2;
      dst.lm_rgb[1] = b2;
      dst.lm_rgb[2] = b2;
      out_specs.push_back(dst);
    }
  }

  uint64_t h = kFnv1aOffset;
  if (!out_specs.empty()) {
    h = HashBytesFnv1a(h, out_specs.data(), out_specs.size() * sizeof(ShiftCrowdSpectatorState));
  }
  out_hash = h;
  return true;
}

// Helper: orthonormalize 3x3 row-vector basis into unit quaternion (x,y,z,w).
inline void OrthonormalBasisRowsToQuat(const float rx[3], const float ry[3], const float rz[3],
                                       float out_q[4]) {
  auto norm3 = [](const float v[3], float o[3], const float fb[3]) {
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (std::isfinite(l) && l > 1e-6f) {
      o[0] = v[0] / l;
      o[1] = v[1] / l;
      o[2] = v[2] / l;
    } else {
      o[0] = fb[0];
      o[1] = fb[1];
      o[2] = fb[2];
    }
  };
  const float fx[3] = {1.0f, 0.0f, 0.0f};
  const float fy[3] = {0.0f, 1.0f, 0.0f};
  const float fz[3] = {0.0f, 0.0f, 1.0f};
  float bx[3], by[3], bz[3];
  norm3(rx, bx, fx);
  norm3(ry, by, fy);
  norm3(rz, bz, fz);

  // Column-basis rotation matrix R = [bx, by, bz] (col 0 = local X, col 1 = local Y, col 2 = local Z).
  const float m00 = bx[0], m01 = by[0], m02 = bz[0];
  const float m10 = bx[1], m11 = by[1], m12 = bz[1];
  const float m20 = bx[2], m21 = by[2], m22 = bz[2];
  const float tr = m00 + m11 + m22;
  float qx = 0.0f, qy = 0.0f, qz = 0.0f, qw = 1.0f;
  if (tr > 0.0f) {
    const float s = std::sqrt(tr + 1.0f) * 2.0f;
    qw = 0.25f * s;
    qx = (m21 - m12) / s;
    qy = (m02 - m20) / s;
    qz = (m10 - m01) / s;
  } else if (m00 > m11 && m00 > m22) {
    const float s = std::sqrt(std::max(1.0f + m00 - m11 - m22, 1e-8f)) * 2.0f;
    qw = (m21 - m12) / s;
    qx = 0.25f * s;
    qy = (m01 + m10) / s;
    qz = (m02 + m20) / s;
  } else if (m11 > m22) {
    const float s = std::sqrt(std::max(1.0f + m11 - m00 - m22, 1e-8f)) * 2.0f;
    qw = (m02 - m20) / s;
    qx = (m01 + m10) / s;
    qy = 0.25f * s;
    qz = (m12 + m21) / s;
  } else {
    const float s = std::sqrt(std::max(1.0f + m22 - m00 - m11, 1e-8f)) * 2.0f;
    qw = (m10 - m01) / s;
    qx = (m02 + m20) / s;
    qy = (m12 + m21) / s;
    qz = 0.25f * s;
  }
  const float ql = std::sqrt(qx * qx + qy * qy + qz * qz + qw * qw);
  if (std::isfinite(ql) && ql > 1e-6f) {
    out_q[0] = qx / ql;
    out_q[1] = qy / ql;
    out_q[2] = qz / ql;
    out_q[3] = qw / ql;
  } else {
    out_q[0] = 0.0f;
    out_q[1] = 0.0f;
    out_q[2] = 0.0f;
    out_q[3] = 1.0f;
  }
}

// 2. Trackside Animated Objects: CAnimatedModelPresentation@Presentation_Unified
//    (pres + 120..+124, vtbl 0x821697D4).
template <typename ReadU32Fn, typename ReadU8Fn, typename ReadF32Fn>
inline bool ReadFm3AnimatedObjects(uint32_t pres_addr, bool neg_z, float real_time_s,
                                   ReadU32Fn&& read_u32, ReadU8Fn&& read_u8,
                                   ReadF32Fn&& read_f32,
                                   std::vector<ShiftAnimatedObjectState>& out_objs) {
  out_objs.clear();
  if (!IsPlausibleGuestPtr(pres_addr)) return false;

  uint32_t vec_begin = 0u, vec_end = 0u;
  if (!read_u32(pres_addr + kPresAnimVecBegin, vec_begin) ||
      !read_u32(pres_addr + kPresAnimVecEnd, vec_end)) {
    return false;
  }
  if (vec_end < vec_begin || ((vec_end - vec_begin) & 3u) != 0u) return false;
  const uint32_t count = (vec_end - vec_begin) / 4u;
  if (count > kAnimModelMaxObjects) return false;
  if (count == 0u) return true;
  if (!IsPlausibleGuestPtr(vec_begin)) return false;

  const float zsf = neg_z ? -1.0f : 1.0f;
  out_objs.reserve(count);

  for (uint32_t i = 0u; i < count; ++i) {
    uint32_t anim_ptr = 0u;
    if (!read_u32(vec_begin + i * 4u, anim_ptr) || !IsPlausibleGuestPtr(anim_ptr)) continue;

    uint32_t vtbl = 0u, res_ptr = 0u;
    uint8_t visible = 0u;
    if (!read_u32(anim_ptr, vtbl) || !IsFm3AnimModelVtable(vtbl)) continue;
    if (!read_u32(anim_ptr + kAnimModelResourcePtr, res_ptr) || !IsPlausibleGuestPtr(res_ptr)) {
      continue;
    }
    if (!read_u8(anim_ptr + kAnimModelVisibleFlag, visible) || visible == 0u) continue;

    float m[16]{};
    bool ok = true;
    for (uint32_t k = 0u; k < 16u; ++k) {
      if (!read_f32(anim_ptr + kAnimModelWorldMatrix + k * 4u, m[k]) || !std::isfinite(m[k])) {
        ok = false;
        break;
      }
    }
    if (!ok) continue;
    if (std::fabs(m[12]) > kMaxWorldCoordM || std::fabs(m[13]) > kMaxWorldCoordM ||
        std::fabs(m[14]) > kMaxWorldCoordM) {
      continue;
    }

    // Row-major local X, Y, Z axes in world space with optional Z negation.
    const float rx[3] = {m[0], m[1], m[2] * zsf};
    const float ry[3] = {m[4], m[5], m[6] * zsf};
    const float rz[3] = {m[8], m[9], m[10] * zsf};

    ShiftAnimatedObjectState ao{};
    ao.pos[0] = double(m[12]);
    ao.pos[1] = double(m[13]);
    ao.pos[2] = double(m[14] * zsf);
    ao.basis_3x3[0] = rx[0];
    ao.basis_3x3[1] = rx[1];
    ao.basis_3x3[2] = rx[2];
    ao.basis_3x3[3] = ry[0];
    ao.basis_3x3[4] = ry[1];
    ao.basis_3x3[5] = ry[2];
    ao.basis_3x3[6] = rz[0];
    ao.basis_3x3[7] = rz[1];
    ao.basis_3x3[8] = rz[2];
    OrthonormalBasisRowsToQuat(rx, ry, rz, ao.quat);
    ao.scale = 1.0f;
    ao.anim_time_s = real_time_s;
    ao.kind = 0u;
    ao.flags = SHIFT_ANIM_OBJ_FLAG_EXACT_XFORM | SHIFT_ANIM_OBJ_FLAG_AFFINE_3X4;
    ao.instance_id = (uint64_t(anim_ptr) << 16u);
    out_objs.push_back(ao);
  }
  return true;
}

// 3. Particles: CParticlePresentation (pres + 132, vtbl 0x8200170C / 0x8216983C).
//    Retail FM3 runs CParticleSystemNew (+16) RB-tree of CParticleEmitter* (80B SParticleNew).
//    Legacy FM2 arrays (+372 Glass, +476 Smoke, +596 Sparks) are kept strictly for +368 == 0.
inline const char* MapFm3SmokeConfigToEffectName(uint32_t config_idx) {
  // Exact XML order in FM3 Media/Effects/particles.xml <smoke>:
  //   0 = engine_smoke, 1 = tire_smoke, 2 = tire_dust, 3 = tire_grass, 4 = tire_dirt
  switch (config_idx) {
    case 2u:
      return "dust1";
    case 3u:
    case 4u:
      return "offroad_dust";
    case 0u:
    case 1u:
    default:
      return "smoke";
  }
}

// Reads a 28-byte Xbox 360 Dinkumware MSVC std::string (+4 _Buf[16]/_Ptr, +20 _Mysize, +24 _Myres).
template <typename ReadU32Fn, typename ReadU8Fn>
inline bool ReadGuestMsvcString(uint32_t str_addr, ReadU32Fn&& read_u32, ReadU8Fn&& read_u8,
                                char* out_buf, size_t out_cap) {
  if (!out_buf || out_cap == 0u || !IsPlausibleGuestPtr(str_addr)) return false;
  out_buf[0] = '\0';
  uint32_t sz = 0u, cap = 0u;
  if (!read_u32(str_addr + 20u, sz) || !read_u32(str_addr + 24u, cap)) return false;
  if (sz == 0u || sz > 128u || cap < 15u || cap > 4096u || sz > cap) return false;
  uint32_t data_addr = str_addr + 4u;
  if (cap >= 16u) {
    if (!read_u32(str_addr + 4u, data_addr) || !IsPlausibleGuestPtr(data_addr)) return false;
  }
  const size_t copy_len = std::min<size_t>(sz, out_cap - 1u);
  for (size_t i = 0u; i < copy_len; ++i) {
    uint8_t ch = 0u;
    if (!read_u8(data_addr + static_cast<uint32_t>(i), ch) || ch == 0u) {
      out_buf[i] = '\0';
      return i > 0u;
    }
    if (ch < 0x20u || ch > 0x7Eu) return false;
    out_buf[i] = static_cast<char>(ch);
  }
  out_buf[copy_len] = '\0';
  return copy_len > 0u;
}

template <typename ReadU32Fn, typename ReadU16Fn, typename ReadU8Fn, typename ReadF32Fn>
inline bool ReadFm3Particles(uint32_t pres_addr, bool neg_z,
                             ReadU32Fn&& read_u32, ReadU16Fn&& read_u16,
                             ReadU8Fn&& read_u8, ReadF32Fn&& read_f32,
                             std::vector<ShiftParticleEmitterState>& out_emitters,
                             std::vector<ShiftParticleState>& out_particles,
                             uint64_t& out_hash) {
  out_emitters.clear();
  out_particles.clear();
  out_hash = 0u;
  if (!IsPlausibleGuestPtr(pres_addr)) return false;

  uint32_t part_ptr = 0u;
  if (!read_u32(pres_addr + kPresParticlePtr, part_ptr) || !IsPlausibleGuestPtr(part_ptr)) {
    return false;
  }
  uint32_t vtbl = 0u;
  if (!read_u32(part_ptr, vtbl) || !IsFm3ParticlePresVtable(vtbl)) {
    return false;
  }

  // Verified in sub_82889E98 / sub_82AF9848 + BuildVulkanVpFromGuestView:
  // CParticleSystemNew (and classic) particles live in the same world space as view+16 & CPhysicsBody.
  const float zsf = neg_z ? -1.0f : 1.0f;

  // Presentation_Unified::Render (sub_82AF9848) unconditionally runs CParticleSystemNew (+16).
  // Presentation_R1::Render (sub_82889E98) switches on *(u8*)(part_ptr + 368) (1 in retail FM3).
  uint8_t use_new_byte = 0u;
  const bool is_unified =
      (vtbl == kParticlePresUnifiedDerivedVtable || vtbl == kParticlePresVtable);
  const bool use_new =
      is_unified || (read_u8(part_ptr + kParticleUseNewFlag, use_new_byte) && use_new_byte != 0u);

  if (use_new) {
    const uint32_t sys_new = part_ptr + kParticleSysNewOffset;
    uint32_t head = 0u, tree_size = 0u;
    uint8_t head_is_nil = 0u;
    if (!read_u32(sys_new + kParticleSysNewTreeHead, head) ||
        !read_u32(sys_new + kParticleSysNewTreeSize, tree_size) ||
        !IsPlausibleGuestPtr(head) || tree_size > kParticleMaxEmitters ||
        !read_u8(head + kParticleNodeIsNil, head_is_nil) || head_is_nil == 0u) {
      return false;
    }

    uint8_t voxel_cull_enabled = 0u;
    (void)read_u8(kParticleVoxelCullFlagAddr, voxel_cull_enabled);

    // Traverse Dinkumware RB-tree in-order matching sub_822BF6F8 (head+0 = leftmost = begin()).
    uint32_t cur = 0u;
    if (!read_u32(head + kParticleNodeLeft, cur)) return false;

    uint32_t visited_nodes[kParticleMaxEmitters]{};
    uint32_t visited_count = 0u;
    uint32_t total_accepted = 0u;

    while (cur != head && IsPlausibleGuestPtr(cur) && visited_count < kParticleMaxEmitters &&
           total_accepted < kParticleMaxTotal) {
      bool cycle = false;
      for (uint32_t vi = 0u; vi < visited_count; ++vi) {
        if (visited_nodes[vi] == cur) {
          cycle = true;
          break;
        }
      }
      if (cycle) break;
      visited_nodes[visited_count++] = cur;

      uint8_t cur_is_nil = 1u;
      if (!read_u8(cur + kParticleNodeIsNil, cur_is_nil) || cur_is_nil != 0u) break;

      uint32_t emitter_ptr = 0u;
      if (read_u32(cur + kParticleNodeEmitterPtr, emitter_ptr) && IsPlausibleGuestPtr(emitter_ptr)) {
        uint32_t rend_ptr = 0u, rend_vtbl = 0u;
        uint32_t ring_data = 0u, ring_head = 0u, ring_cap = 0u, ring_cnt = 0u;
        if (read_u32(emitter_ptr + kParticleEmitterRendererPtr, rend_ptr) &&
            IsPlausibleGuestPtr(rend_ptr) && read_u32(rend_ptr, rend_vtbl) &&
            (rend_vtbl == kParticleStdRendererVtable || rend_vtbl == kParticleLineRendererVtable) &&
            read_u32(emitter_ptr + kParticleEmitterRingData, ring_data) &&
            read_u32(emitter_ptr + kParticleEmitterRingHead, ring_head) &&
            read_u32(emitter_ptr + kParticleEmitterRingCap, ring_cap) &&
            read_u32(emitter_ptr + kParticleEmitterRingCount, ring_cnt) &&
            ring_cnt > 0u && ring_cap > 0u && ring_cap <= kParticleMaxPerSystem &&
            ring_cnt <= ring_cap && IsPlausibleGuestPtr(ring_data)) {
          char eff_name[64]{};
          const bool got_name =
              ReadGuestMsvcString(cur + kParticleNodeKeyStr, read_u32, read_u8, eff_name,
                                  sizeof(eff_name)) ||
              ReadGuestMsvcString(emitter_ptr + kParticleEmitterNameStr, read_u32, read_u8,
                                  eff_name, sizeof(eff_name));
          if (got_name) {
            const uint32_t first_idx = static_cast<uint32_t>(out_particles.size());
            const bool is_std_renderer = (rend_vtbl == kParticleStdRendererVtable);
            for (uint32_t i = 0u; i < ring_cnt && total_accepted < kParticleMaxTotal; ++i) {
              const uint32_t slot = (ring_head + i) % ring_cap;
              const uint32_t pa = ring_data + slot * kParticleNewStride;
              uint8_t alive = 0u;
              if (!read_u8(pa + kParticleNewAlive, alive) || alive == 0u) continue;
              if (is_std_renderer && voxel_cull_enabled != 0u) {
                uint8_t lod_fade = 0u;
                if (!read_u8(pa + kParticleNewLodFade, lod_fade) || lod_fade == 0u) continue;
              }
              float pos[3]{};
              uint16_t vel_h[3]{};
              uint16_t life_h = 0u, rem_h = 0u, size_h = 0u, angle_h = 0u;
              if (!read_f32(pa + 0u, pos[0]) || !read_f32(pa + 4u, pos[1]) ||
                  !read_f32(pa + 8u, pos[2]) ||
                  !read_u16(pa + kParticleNewVelF16 + 0u, vel_h[0]) ||
                  !read_u16(pa + kParticleNewVelF16 + 2u, vel_h[1]) ||
                  !read_u16(pa + kParticleNewVelF16 + 4u, vel_h[2]) ||
                  !read_u16(pa + kParticleNewLifeF16, life_h) ||
                  !read_u16(pa + kParticleNewRemLifeF16, rem_h) ||
                  !read_u16(pa + kParticleNewSizeF16, size_h) ||
                  !read_u16(pa + kParticleNewAngleF16, angle_h)) {
                continue;
              }
              float vel[3]{}, life = 0.0f, rem = 0.0f, size = 0.0f, angle = 0.0f;
              if (!HalfToFloat(vel_h[0], vel[0]) || !HalfToFloat(vel_h[1], vel[1]) ||
                  !HalfToFloat(vel_h[2], vel[2]) || !HalfToFloat(life_h, life) ||
                  !HalfToFloat(rem_h, rem) || !HalfToFloat(size_h, size) ||
                  !HalfToFloat(angle_h, angle)) {
                continue;
              }
              if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2]) ||
                  std::fabs(pos[0]) > kMaxWorldCoordM || std::fabs(pos[1]) > kMaxWorldCoordM ||
                  std::fabs(pos[2]) > kMaxWorldCoordM) {
                continue;
              }
              const float age_sec = life - rem;
              if (life <= 1e-4f || rem <= 0.0f || age_sec < 0.0f || age_sec >= life) continue;

              ShiftParticleState p{};
              p.pos[0] = pos[0];
              p.pos[1] = pos[1];
              p.pos[2] = pos[2] * zsf;
              p.vel[0] = vel[0];
              p.vel[1] = vel[1];
              p.vel[2] = vel[2] * zsf;
              // Raw retail half-extent radius in meters (engine multiplies by 2.0x uniformly).
              const float half_r = std::clamp(std::fabs(size), 0.005f, 30.0f);
              p.size_x = half_r;
              p.size_y = half_r;
              p.age_sec = age_sec;
              p.lifetime_sec = life;
              p.rotation_rad = angle;
              p.rand_seed = float(slot & 255u);
              out_particles.push_back(p);
              ++total_accepted;
            }
            const uint32_t emitted = static_cast<uint32_t>(out_particles.size()) - first_idx;
            if (emitted > 0u) {
              ShiftParticleEmitterState em{};
              std::strncpy(em.effect_name, eff_name, sizeof(em.effect_name) - 1u);
              em.first_particle = first_idx;
              em.particle_count = emitted;
              em.flags = 0u;
              out_emitters.push_back(em);
            }
          }
        }
      }

      // Advance RB-tree iterator (exact Dinkumware successor matching sub_822BF6F8).
      uint32_t right = 0u;
      uint8_t right_nil = 1u;
      if (!read_u32(cur + kParticleNodeRight, right)) break;
      if (IsPlausibleGuestPtr(right) && read_u8(right + kParticleNodeIsNil, right_nil) &&
          right_nil == 0u) {
        cur = right;
        for (uint32_t steps = 0u; steps < kParticleMaxEmitters; ++steps) {
          uint32_t left = 0u;
          uint8_t left_nil = 1u;
          if (!read_u32(cur + kParticleNodeLeft, left) || !IsPlausibleGuestPtr(left) ||
              !read_u8(left + kParticleNodeIsNil, left_nil) || left_nil != 0u) {
            break;
          }
          cur = left;
        }
      } else {
        uint32_t parent = 0u;
        uint8_t parent_nil = 1u;
        for (uint32_t steps = 0u; steps < kParticleMaxEmitters; ++steps) {
          if (!read_u32(cur + kParticleNodeParent, parent) || !IsPlausibleGuestPtr(parent) ||
              !read_u8(parent + kParticleNodeIsNil, parent_nil) || parent_nil != 0u) {
            cur = parent;
            break;
          }
          uint32_t pright = 0u;
          if (!read_u32(parent + kParticleNodeRight, pright) || cur != pright) {
            cur = parent;
            break;
          }
          cur = parent;
        }
      }
    }

    uint64_t h = kFnv1aOffset;
    if (!out_emitters.empty()) {
      h = HashBytesFnv1a(h, out_emitters.data(),
                         out_emitters.size() * sizeof(ShiftParticleEmitterState));
    }
    if (!out_particles.empty()) {
      h = HashBytesFnv1a(h, out_particles.data(),
                         out_particles.size() * sizeof(ShiftParticleState));
    }
    out_hash = h;
    return true;
  }

  // Legacy FM2 classic fallback (strictly when Presentation_R1 +368 == 0):
  //   0: "smoke", 1: "dust1", 2: "offroad_dust", 3: "sparkscollision", 4: "smokecollision"
  static constexpr const char* kBucketNames[5] = {
      "smoke", "dust1", "offroad_dust", "sparkscollision", "smokecollision",
  };
  std::array<std::vector<ShiftParticleState>, 5> buckets;
  uint32_t total_accepted = 0u;

  auto validate_and_push = [&](size_t bucket_idx, const float pos[3], const float vel[3],
                               float age, float life, float sx, float sy, float rot, float seed) {
    if (total_accepted >= kParticleMaxTotal) return;
    if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2]) ||
        !std::isfinite(age) || !std::isfinite(life) || !std::isfinite(sx) || !std::isfinite(sy)) {
      return;
    }
    if (life <= 1e-4f || age < 0.0f || age >= life) return;
    if (std::fabs(pos[0]) > kMaxWorldCoordM || std::fabs(pos[1]) > kMaxWorldCoordM ||
        std::fabs(pos[2]) > kMaxWorldCoordM) {
      return;
    }
    ShiftParticleState p{};
    p.pos[0] = pos[0];
    p.pos[1] = pos[1];
    p.pos[2] = pos[2] * zsf;
    p.vel[0] = std::isfinite(vel[0]) ? vel[0] : 0.0f;
    p.vel[1] = std::isfinite(vel[1]) ? vel[1] : 0.0f;
    p.vel[2] = std::isfinite(vel[2]) ? (vel[2] * zsf) : 0.0f;
    p.size_x = std::clamp(std::fabs(sx), 0.005f, 30.0f);
    p.size_y = std::clamp(std::fabs(sy), 0.005f, 30.0f);
    p.age_sec = age;
    p.lifetime_sec = life;
    p.rotation_rad = std::isfinite(rot) ? rot : 0.0f;
    p.rand_seed = seed;
    buckets[bucket_idx].push_back(p);
    ++total_accepted;
  };

  // A. CParticleSystem_Smoke (+476, vtbl 0x821075AC, stride 96B — verified sub_828AC100 / sub_828AD8D8:
  //    +40 = diameter (half-extent = 0.5*size), +48 = config_idx, +60 = rot_rad; +64 = car_vel!)
  {
    const uint32_t sys = part_ptr + kParticleSmokeOffset;
    uint32_t sv = 0u, arr = 0u, cnt = 0u;
    if (read_u32(sys, sv) && sv == kParticleSmokeVtable &&
        read_u32(sys + kParticleSysArrayPtr, arr) &&
        read_u32(sys + kParticleSysLiveCount, cnt) &&
        cnt > 0u && cnt <= kParticleMaxPerSystem && IsPlausibleGuestPtr(arr)) {
      for (uint32_t i = 0u; i < cnt; ++i) {
        const uint32_t pa = arr + i * kParticleSmokeStride;
        float pos[3]{}, vel[3]{}, age = 0.0f, life = 0.0f, diameter = 0.5f, rot = 0.0f;
        uint32_t cfg = 0u;
        if (!read_f32(pa + 0u, pos[0]) || !read_f32(pa + 4u, pos[1]) || !read_f32(pa + 8u, pos[2]) ||
            !read_f32(pa + 16u, vel[0]) || !read_f32(pa + 20u, vel[1]) || !read_f32(pa + 24u, vel[2]) ||
            !read_f32(pa + 32u, age) || !read_f32(pa + 36u, life) ||
            !read_f32(pa + 40u, diameter) || !read_u32(pa + 48u, cfg) ||
            !read_f32(pa + 60u, rot)) {
          continue;
        }
        size_t bi = 0u;
        if (cfg == 2u) bi = 1u;
        else if (cfg == 3u || cfg == 4u) bi = 2u;
        const float half_r = 0.5f * std::fabs(diameter);
        validate_and_push(bi, pos, vel, age, life, half_r, half_r, rot, float(i & 255u));
      }
    }
  }

  // B. CParticleSystem_Sparks (+596, vtbl 0x821075D0, stride 96B)
  {
    const uint32_t sys = part_ptr + kParticleSparksOffset;
    uint32_t sv = 0u, arr = 0u, cnt = 0u;
    if (read_u32(sys, sv) && sv == kParticleSparksVtable &&
        read_u32(sys + kParticleSysArrayPtr, arr) &&
        read_u32(sys + kParticleSysLiveCount, cnt) &&
        cnt > 0u && cnt <= kParticleMaxPerSystem && IsPlausibleGuestPtr(arr)) {
      for (uint32_t i = 0u; i < cnt; ++i) {
        const uint32_t pa = arr + i * kParticleSparksStride;
        float pos[3]{}, vel[3]{}, age = 0.0f, life = 0.0f;
        if (!read_f32(pa + 0u, pos[0]) || !read_f32(pa + 4u, pos[1]) || !read_f32(pa + 8u, pos[2]) ||
            !read_f32(pa + 16u, vel[0]) || !read_f32(pa + 20u, vel[1]) || !read_f32(pa + 24u, vel[2]) ||
            !read_f32(pa + 32u, age) || !read_f32(pa + 36u, life)) {
          continue;
        }
        // Retail particles.xml <spark><collision>: width=0.05m, length=0.20m -> half-extents 0.025, 0.10
        validate_and_push(3u, pos, vel, age, life, 0.025f, 0.10f, 0.0f, float(i & 255u));
      }
    }
  }

  // C. CParticleSystem_Glass (+372, vtbl 0x82107588, stride 176B)
  {
    const uint32_t sys = part_ptr + kParticleGlassOffset;
    uint32_t sv = 0u, arr = 0u, cnt = 0u;
    if (read_u32(sys, sv) && sv == kParticleGlassVtable &&
        read_u32(sys + kParticleSysArrayPtr, arr) &&
        read_u32(sys + kParticleSysLiveCount, cnt) &&
        cnt > 0u && cnt <= kParticleMaxPerSystem && IsPlausibleGuestPtr(arr)) {
      for (uint32_t i = 0u; i < cnt; ++i) {
        const uint32_t pa = arr + i * kParticleGlassStride;
        float pos[3]{}, vel[3]{}, age = 0.0f, life = 0.0f;
        if (!read_f32(pa + 0u, pos[0]) || !read_f32(pa + 4u, pos[1]) || !read_f32(pa + 8u, pos[2]) ||
            !read_f32(pa + 16u, vel[0]) || !read_f32(pa + 20u, vel[1]) || !read_f32(pa + 24u, vel[2]) ||
            !read_f32(pa + 32u, age) || !read_f32(pa + 36u, life)) {
          continue;
        }
        // Retail particles.xml <glass><shatter_glass>: ~0.10m shard -> 0.05m half-extent
        validate_and_push(4u, pos, vel, age, life, 0.05f, 0.05f, 0.0f, float(i & 255u));
      }
    }
  }

  out_particles.reserve(total_accepted);
  for (size_t bi = 0u; bi < 5u; ++bi) {
    if (buckets[bi].empty()) continue;
    ShiftParticleEmitterState em{};
    std::strncpy(em.effect_name, kBucketNames[bi], sizeof(em.effect_name) - 1u);
    em.first_particle = static_cast<uint32_t>(out_particles.size());
    em.particle_count = static_cast<uint32_t>(buckets[bi].size());
    em.flags = 0u;
    out_emitters.push_back(em);
    out_particles.insert(out_particles.end(), buckets[bi].begin(), buckets[bi].end());
  }

  uint64_t h = kFnv1aOffset;
  if (!out_emitters.empty()) {
    h = HashBytesFnv1a(h, out_emitters.data(),
                       out_emitters.size() * sizeof(ShiftParticleEmitterState));
  }
  if (!out_particles.empty()) {
    h = HashBytesFnv1a(h, out_particles.data(),
                       out_particles.size() * sizeof(ShiftParticleState));
  }
  out_hash = h;
  return true;
}

// 4. Skidmarks: CSkidMarks static global (0x82C23910).
template <typename ReadU32Fn, typename ReadU16Fn, typename ReadF32Fn>
inline bool ReadFm3Skidmarks(uint32_t skid_global_addr, bool neg_z,
                             ReadU32Fn&& read_u32, ReadU16Fn&& read_u16,
                             ReadF32Fn&& read_f32,
                             std::vector<ShiftSkidQuadState>& out_quads,
                             uint64_t& out_hash) {
  out_quads.clear();
  out_hash = 0u;
  if (!IsPlausibleGuestPtr(skid_global_addr)) return false;

  uint32_t vb_ptr = 0u, ib_ptr = 0u, used_quads = 0u, ib_read = 0u, ib_write = 0u;
  if (!read_u32(skid_global_addr + kSkidVbPtr, vb_ptr) ||
      !read_u32(skid_global_addr + kSkidIbPtr, ib_ptr) ||
      !read_u32(skid_global_addr + kSkidUsedQuads, used_quads) ||
      !read_u32(skid_global_addr + kSkidIbRead, ib_read) ||
      !read_u32(skid_global_addr + kSkidIbWrite, ib_write)) {
    return false;
  }
  if (!IsPlausibleGuestPtr(vb_ptr) || !IsPlausibleGuestPtr(ib_ptr)) return false;
  if (ib_read > kSkidMaxIndices || ib_write > kSkidMaxIndices ||
      (ib_read & 3u) != 0u || (ib_write & 3u) != 0u) {
    return false;
  }

  uint64_t h = kFnv1aOffset;
  h = HashBytesFnv1a(h, &used_quads, sizeof(used_quads));
  h = HashBytesFnv1a(h, &ib_read, sizeof(ib_read));
  h = HashBytesFnv1a(h, &ib_write, sizeof(ib_write));

  if (used_quads == 0u) {
    out_hash = h;
    return true;
  }

  const uint32_t max_q = std::min<uint32_t>(used_quads, kSkidMaxQuads);
  const float zsf = neg_z ? -1.0f : 1.0f;
  constexpr float kMaxEdgeSq = kSkidMaxEdgeM * kSkidMaxEdgeM;

  auto dist_sq = [](const float a[3], const float b[3]) {
    const float dx = b[0] - a[0];
    const float dy = b[1] - a[1];
    const float dz = b[2] - a[2];
    return dx * dx + dy * dy + dz * dz;
  };

  auto emit_span = [&](uint32_t idx_start, uint32_t idx_end) {
    for (uint32_t idx = idx_start; idx + 3u < idx_end && out_quads.size() < max_q; idx += 4u) {
      uint16_t vi[4]{};
      if (!read_u16(ib_ptr + (idx + 0u) * 2u, vi[0]) ||
          !read_u16(ib_ptr + (idx + 1u) * 2u, vi[1]) ||
          !read_u16(ib_ptr + (idx + 2u) * 2u, vi[2]) ||
          !read_u16(ib_ptr + (idx + 3u) * 2u, vi[3])) {
        continue;
      }
      if (vi[0] >= kSkidMaxVertices || vi[1] >= kSkidMaxVertices ||
          vi[2] >= kSkidMaxVertices || vi[3] >= kSkidMaxVertices) {
        continue;
      }

      ShiftSkidQuadState q{};
      bool ok = true;
      for (uint32_t k = 0u; k < 4u; ++k) {
        const uint32_t va = vb_ptr + uint32_t(vi[k]) * kSkidVertexStride;
        float x = 0.0f, y = 0.0f, z = 0.0f, u = 0.0f, v = 0.0f;
        uint32_t argb = 0u;
        if (!read_f32(va + 0u, x) || !read_f32(va + 4u, y) || !read_f32(va + 8u, z) ||
            !read_f32(va + 12u, u) || !read_f32(va + 16u, v) || !read_u32(va + 24u, argb) ||
            !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
            !std::isfinite(u) || !std::isfinite(v) ||
            std::fabs(x) > kMaxWorldCoordM || std::fabs(y) > kMaxWorldCoordM ||
            std::fabs(z) > kMaxWorldCoordM) {
          ok = false;
          break;
        }
        q.v[k].pos[0] = x;
        q.v[k].pos[1] = y;
        q.v[k].pos[2] = z * zsf;
        q.v[k].u = u;
        q.v[k].v = v;
        q.v[k].argb = argb;
      }
      if (!ok) continue;
      if (dist_sq(q.v[0].pos, q.v[1].pos) > kMaxEdgeSq ||
          dist_sq(q.v[1].pos, q.v[2].pos) > kMaxEdgeSq ||
          dist_sq(q.v[2].pos, q.v[3].pos) > kMaxEdgeSq ||
          dist_sq(q.v[3].pos, q.v[0].pos) > kMaxEdgeSq ||
          dist_sq(q.v[0].pos, q.v[2].pos) > kMaxEdgeSq) {
        continue;
      }
      out_quads.push_back(q);
    }
  };

  out_quads.reserve(max_q);
  if (ib_read < ib_write) {
    emit_span(ib_read, ib_write);
  } else {
    emit_span(ib_read, kSkidMaxIndices);
    emit_span(0u, ib_write);
  }

  if (!out_quads.empty()) {
    h = HashBytesFnv1a(h, out_quads.data(), out_quads.size() * sizeof(ShiftSkidQuadState));
  }
  out_hash = h;
  return true;
}

// 5. Driving Line: CRaceLineRenderData* (0x82C23284) + CPresentationRaceLine* (0x82C23288 / view+460).
//    Exact 54-segment braking color/alpha ramp and off-line desaturation from sub_822A2E20.
template <typename ReadU32Fn, typename ReadU8Fn, typename ReadF32Fn>
inline bool ReadFm3DrivingLine(uint32_t render_data_ptr, uint32_t raceline_ptr, bool neg_z,
                               ReadU32Fn&& read_u32, ReadU8Fn&& read_u8,
                               ReadF32Fn&& read_f32,
                               std::vector<ShiftDrivingLineVertex>& out_verts) {
  out_verts.clear();
  if (!IsPlausibleGuestPtr(render_data_ptr) || !IsPlausibleGuestPtr(raceline_ptr)) return false;

  uint32_t vis_mode = 0u;
  if (!read_u32(raceline_ptr + kRaceLineVisMode, vis_mode) || vis_mode > 2u) {
    return false;
  }
  if (vis_mode == 0u) return true;  // Driving line explicitly Off.

  uint32_t ailine_ptr = 0u;
  if (!read_u32(render_data_ptr + 0u, ailine_ptr) || !IsPlausibleGuestPtr(ailine_ptr)) {
    return false;
  }
  uint32_t num_wp = 0u;
  if (!read_u32(ailine_ptr + kAiLineNumWaypoints, num_wp) ||
      num_wp < 4u || num_wp > kAiLineMaxWaypoints) {
    return false;
  }

  uint32_t x_base = 0u, z_base = 0u, y_base = 0u;
  uint32_t x_dir = 0u, z_dir = 0u, y_dir = 0u, lat_t = 0u;
  if (!read_u32(ailine_ptr + kAiLineXBase, x_base) ||
      !read_u32(ailine_ptr + kAiLineZBase, z_base) ||
      !read_u32(ailine_ptr + kAiLineYBase, y_base) ||
      !read_u32(ailine_ptr + kAiLineXDir, x_dir) ||
      !read_u32(ailine_ptr + kAiLineZDir, z_dir) ||
      !read_u32(ailine_ptr + kAiLineYDir, y_dir) ||
      !read_u32(ailine_ptr + kAiLineLatT, lat_t)) {
    return false;
  }
  if (!IsPlausibleGuestPtr(x_base) || !IsPlausibleGuestPtr(z_base) ||
      !IsPlausibleGuestPtr(y_base) || !IsPlausibleGuestPtr(x_dir) ||
      !IsPlausibleGuestPtr(z_dir) || !IsPlausibleGuestPtr(y_dir) ||
      !IsPlausibleGuestPtr(lat_t)) {
    return false;
  }

  uint32_t lut_ptr = 0u, raw_cur_wp = 0u;
  float max_spd = 0.0f, min_spd = 0.0f, car_spd = 0.0f, lat_off = 0.0f;
  if (!read_u32(raceline_ptr + kRaceLineBrakingLut, lut_ptr) || !IsPlausibleGuestPtr(lut_ptr) ||
      !read_f32(raceline_ptr + kRaceLineMaxSpeed, max_spd) ||
      !read_f32(raceline_ptr + kRaceLineMinSpeed, min_spd) ||
      !read_f32(raceline_ptr + kRaceLineCarSpeed, car_spd) ||
      !read_f32(raceline_ptr + kRaceLineLatOffset, lat_off) ||
      !read_u32(raceline_ptr + kRaceLineCurWpIdx, raw_cur_wp)) {
    return false;
  }
  if (!std::isfinite(max_spd) || !std::isfinite(min_spd) || !std::isfinite(car_spd) ||
      !std::isfinite(lat_off)) {
    return false;
  }

  const int32_t cur_wp = static_cast<int32_t>(raw_cur_wp);
  const int32_t nwp = static_cast<int32_t>(num_wp);
  const float zsf = neg_z ? -1.0f : 1.0f;

  auto wrap_wp = [nwp](int32_t idx) -> uint32_t {
    int32_t r = idx % nwp;
    if (r < 0) r += nwp;
    return static_cast<uint32_t>(r);
  };

  auto read_wp_pos = [&](uint32_t wp, float out_p[3]) -> bool {
    const uint32_t off = wp * 4u;
    float xb = 0.0f, yb = 0.0f, zb = 0.0f;
    float xd = 0.0f, yd = 0.0f, zd = 0.0f, lt = 0.0f;
    if (!read_f32(x_base + off, xb) || !read_f32(y_base + off, yb) || !read_f32(z_base + off, zb) ||
        !read_f32(x_dir + off, xd) || !read_f32(y_dir + off, yd) || !read_f32(z_dir + off, zd) ||
        !read_f32(lat_t + off, lt)) {
      return false;
    }
    const float px = xb + xd * lt;
    const float py = yb + yd * lt + kRaceLineHoverM;
    const float pz = (zb + zd * lt) * zsf;
    if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz) ||
        std::fabs(px) > kMaxWorldCoordM || std::fabs(py) > kMaxWorldCoordM ||
        std::fabs(pz) > kMaxWorldCoordM) {
      return false;
    }
    out_p[0] = px;
    out_p[1] = py;
    out_p[2] = pz;
    return true;
  };

  // Start at (cur_wp - 12) aligned down to an even index, stepping +2 for 54 segments (sub_822A2E20).
  const int32_t start_wp = (cur_wp - 12) & ~1;
  const float off_line = std::clamp((std::fabs(lat_off) - 1.0f) * 4.0f, 0.0f, 1.0f);

  out_verts.reserve(kRaceLineSegmentCount);
  float arc_len = 0.0f;
  float prev_pos[3]{};
  bool have_prev = false;

  for (uint32_t seg = 0u; seg < kRaceLineSegmentCount; ++seg) {
    const uint32_t wp = wrap_wp(start_wp + static_cast<int32_t>(seg * 2u));
    const uint32_t wp_next = wrap_wp(start_wp + static_cast<int32_t>((seg + 1u) * 2u));

    float p0[3]{}, p1[3]{};
    if (!read_wp_pos(wp, p0) || !read_wp_pos(wp_next, p1)) continue;

    if (have_prev) {
      const float dx = p0[0] - prev_pos[0];
      const float dy = p0[1] - prev_pos[1];
      const float dz = p0[2] - prev_pos[2];
      const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
      if (std::isfinite(d) && d < 25.0f) arc_len += d;
    }
    prev_pos[0] = p0[0];
    prev_pos[1] = p0[1];
    prev_pos[2] = p0[2];
    have_prev = true;

    const float fx = p1[0] - p0[0];
    const float fz = p1[2] - p0[2];
    const float flen = std::sqrt(fx * fx + fz * fz);
    float rx = kRaceLineHalfWidthM;
    float rz = 0.0f;
    if (flen > 1e-4f) {
      rx = (fz / flen) * kRaceLineHalfWidthM;
      rz = (-fx / flen) * kRaceLineHalfWidthM;
    }

    // Braking speed lookup at (wp + 5) % num_wp (sub_822A2E20).
    uint8_t lut_byte = 255u;
    (void)read_u8(lut_ptr + wrap_wp(static_cast<int32_t>(wp) + 5), lut_byte);
    const float target_mps = min_spd + (float(lut_byte) / 255.0f) * (max_spd - min_spd);
    const float delta = target_mps - car_spd;
    const float t = std::clamp(std::fabs(delta) * 0.2f, 0.0f, 1.0f);

    float r = 192.0f, g = 164.0f, b = 52.0f, alpha_scale = 255.0f;
    if (delta <= -1.0f) {
      g = 164.0f - 125.0f * t;  // Braking: yellow -> red
    } else if (delta > 0.0f) {
      if (vis_mode == 1u) {
        r = 192.0f - 143.0f * t;  // Full mode: yellow -> green
        b = 52.0f - 3.0f * t;
      } else {
        alpha_scale = 255.0f * (1.0f - t);  // Braking-only mode: fade out safe segments
      }
    }

    // Off-line desaturation toward neutral gray (192).
    r += (192.0f - r) * off_line;
    g += (192.0f - g) * off_line;
    b += (192.0f - b) * off_line;

    // Retail segment distance alpha profile along seg = 0..53 (sub_822A2E20):
    float seg_alpha = 255.0f;
    if (seg < 6u) {
      seg_alpha = 32.0f * (float(seg) / 6.0f);
    } else if (seg <= 7u) {
      seg_alpha = 32.0f;
    } else if (seg <= 13u) {
      seg_alpha = 32.0f + (255.0f - 32.0f) * (float(seg - 7u) / 6.0f);
    } else {
      seg_alpha = 255.0f * (1.0f - float(seg - 13u) / float(kRaceLineSegmentCount - 13u));
    }
    const float final_a = std::clamp((seg_alpha / 255.0f) * (alpha_scale / 255.0f), 0.0f, 1.0f);

    ShiftDrivingLineVertex v{};
    v.position[0] = p0[0];
    v.position[1] = p0[1];
    v.position[2] = p0[2];
    v.half_width[0] = rx;
    v.half_width[1] = 0.0f;
    v.half_width[2] = rz;
    v.normal[0] = 0.0f;
    v.normal[1] = 1.0f;
    v.normal[2] = 0.0f;
    v.arc_length_m = arc_len;
    v.color_rgba[0] = std::clamp(r / 255.0f, 0.0f, 1.0f);
    v.color_rgba[1] = std::clamp(g / 255.0f, 0.0f, 1.0f);
    v.color_rgba[2] = std::clamp(b / 255.0f, 0.0f, 1.0f);
    v.color_rgba[3] = final_a;
    out_verts.push_back(v);
  }
  return true;
}

}  // namespace fm3_vfx_c5
}  // namespace cobalt::native_renderer::forzatech_bridge
