#include "native_renderer/forzatech_bridge/fm3_vfx_c5.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

using namespace cobalt::native_renderer::forzatech_bridge::fm3_vfx_c5;

struct FakeGuestMem {
  std::unordered_map<uint32_t, uint8_t> bytes;

  void WriteU8(uint32_t addr, uint8_t v) { bytes[addr] = v; }

  void WriteBeU16(uint32_t addr, uint16_t v) {
    bytes[addr + 0u] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
    bytes[addr + 1u] = static_cast<uint8_t>(v & 0xFFu);
  }

  void WriteBeU32(uint32_t addr, uint32_t v) {
    bytes[addr + 0u] = static_cast<uint8_t>((v >> 24u) & 0xFFu);
    bytes[addr + 1u] = static_cast<uint8_t>((v >> 16u) & 0xFFu);
    bytes[addr + 2u] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
    bytes[addr + 3u] = static_cast<uint8_t>(v & 0xFFu);
  }

  void WriteBeF32(uint32_t addr, float v) {
    uint32_t bits = 0u;
    std::memcpy(&bits, &v, sizeof(bits));
    WriteBeU32(addr, bits);
  }

  bool ReadU8(uint32_t addr, uint8_t& out) const {
    auto it = bytes.find(addr);
    if (it == bytes.end()) return false;
    out = it->second;
    return true;
  }

  bool ReadU16(uint32_t addr, uint16_t& out) const {
    uint8_t b0 = 0u, b1 = 0u;
    if (!ReadU8(addr + 0u, b0) || !ReadU8(addr + 1u, b1)) return false;
    out = static_cast<uint16_t>((uint16_t(b0) << 8u) | uint16_t(b1));
    return true;
  }

  bool ReadU32(uint32_t addr, uint32_t& out) const {
    uint8_t b0 = 0u, b1 = 0u, b2 = 0u, b3 = 0u;
    if (!ReadU8(addr + 0u, b0) || !ReadU8(addr + 1u, b1) ||
        !ReadU8(addr + 2u, b2) || !ReadU8(addr + 3u, b3)) {
      return false;
    }
    out = (uint32_t(b0) << 24u) | (uint32_t(b1) << 16u) | (uint32_t(b2) << 8u) | uint32_t(b3);
    return true;
  }

  bool ReadF32(uint32_t addr, float& out) const {
    uint32_t bits = 0u;
    if (!ReadU32(addr, bits)) return false;
    std::memcpy(&out, &bits, sizeof(out));
    return true;
  }
};

uint16_t FloatToHalf(float f) {
  uint32_t bits = 0u;
  std::memcpy(&bits, &f, sizeof(bits));
  const uint32_t sign = (bits >> 16u) & 0x8000u;
  const int32_t exp = static_cast<int32_t>((bits >> 23u) & 0xFFu) - 127;
  const uint32_t mant = bits & 0x007FFFFFu;
  if (exp == 128) return static_cast<uint16_t>(sign | 0x7C00u | (mant ? 0x0200u : 0u));
  if (exp < -14) return static_cast<uint16_t>(sign);
  if (exp > 15) return static_cast<uint16_t>(sign | 0x7BFFu);
  return static_cast<uint16_t>(sign | (uint32_t(exp + 15) << 10u) | (mant >> 13u));
}

bool Near(float a, float b, float eps = 1e-2f) {
  return std::fabs(a - b) <= eps;
}

#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) {                                                               \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
      return false;                                                              \
    }                                                                            \
  } while (0)

bool TestCrowdsPositiveAndNegativeControls() {
  // Exact IEEE-754 half-float checks + NC-C5-1 NaN/Inf rejection.
  float v = 0.0f;
  CHECK(HalfToFloat(0x3C00u, v) && Near(v, 1.0f, 1e-5f));
  CHECK(HalfToFloat(0xC000u, v) && Near(v, -2.0f, 1e-5f));
  CHECK(HalfToFloat(0x0000u, v) && v == 0.0f);
  CHECK(HalfToFloat(0x0001u, v) && v > 0.0f && v < 1e-4f);  // subnormal
  CHECK(!HalfToFloat(0x7C00u, v));                          // +Inf
  CHECK(!HalfToFloat(0xFC00u, v));                          // -Inf
  CHECK(!HalfToFloat(0x7E00u, v));                          // NaN

  FakeGuestMem mem;
  constexpr uint32_t kPres = 0x10000000u;
  constexpr uint32_t kCrowd = 0x10010000u;
  constexpr uint32_t kClusters = 0x10020000u;
  constexpr uint32_t kSpecs = 0x10030000u;

  mem.WriteBeU32(kPres + kPresCrowdPtr, kCrowd);
  mem.WriteBeU32(kCrowd, kCrowdVtable);
  mem.WriteBeF32(kCrowd + kCrowdDensityRatio, 0.5f);  // 4 spectators -> 2 active

  // 2 clusters: cluster 0 valid (4 specs -> 2 active), cluster 1 out-of-range (NC-C5-1).
  mem.WriteBeU32(kCrowd + kCrowdClustersBegin, kClusters);
  mem.WriteBeU32(kCrowd + kCrowdClustersEnd, kClusters + 2u * kCrowdClusterStride);
  mem.WriteBeU32(kCrowd + kCrowdSpecsBegin, kSpecs);
  mem.WriteBeU32(kCrowd + kCrowdSpecsEnd, kSpecs + 4u * kCrowdSpecStride);

  // Cluster 0: center = (100, 10, -25), first=0, count=4.
  mem.WriteBeF32(kClusters + kCrowdClusterCenter + 0u, 100.0f);
  mem.WriteBeF32(kClusters + kCrowdClusterCenter + 4u, 10.0f);
  mem.WriteBeF32(kClusters + kCrowdClusterCenter + 8u, -25.0f);
  mem.WriteBeU32(kClusters + kCrowdClusterFirst, 0u);
  mem.WriteBeU32(kClusters + kCrowdClusterCount, 4u);

  // Cluster 1 (NC-C5-1): out-of-bounds spectator range.
  const uint32_t c1 = kClusters + kCrowdClusterStride;
  mem.WriteBeF32(c1 + kCrowdClusterCenter + 0u, 50.0f);
  mem.WriteBeF32(c1 + kCrowdClusterCenter + 4u, 0.0f);
  mem.WriteBeF32(c1 + kCrowdClusterCenter + 8u, 50.0f);
  mem.WriteBeU32(c1 + kCrowdClusterFirst, 3u);
  mem.WriteBeU32(c1 + kCrowdClusterCount, 10u);

  // Spectator 0: class=0x35 & 0xF = 5, seed=7, lm=200, dx=1.5, dy=0.5, dz=-2.0, yaw=1.0
  mem.WriteU8(kSpecs + 0u, 0x35u);
  mem.WriteU8(kSpecs + 1u, 7u);
  mem.WriteU8(kSpecs + 2u, 200u);
  mem.WriteBeU16(kSpecs + 8u, FloatToHalf(1.5f));
  mem.WriteBeU16(kSpecs + 10u, FloatToHalf(0.5f));
  mem.WriteBeU16(kSpecs + 12u, FloatToHalf(-2.0f));
  mem.WriteBeU16(kSpecs + 14u, FloatToHalf(1.0f));

  // Spectator 1: NaN yaw (NC-C5-1 -> skipped cleanly!)
  const uint32_t s1 = kSpecs + kCrowdSpecStride;
  mem.WriteU8(s1 + 0u, 2u);
  mem.WriteU8(s1 + 1u, 1u);
  mem.WriteU8(s1 + 2u, 128u);
  mem.WriteBeU16(s1 + 8u, FloatToHalf(0.0f));
  mem.WriteBeU16(s1 + 10u, FloatToHalf(0.0f));
  mem.WriteBeU16(s1 + 12u, FloatToHalf(0.0f));
  mem.WriteBeU16(s1 + 14u, 0x7E00u);

  auto rd32 = [&](uint32_t a, uint32_t& o) { return mem.ReadU32(a, o); };
  auto rd16 = [&](uint32_t a, uint16_t& o) { return mem.ReadU16(a, o); };
  auto rd8 = [&](uint32_t a, uint8_t& o) { return mem.ReadU8(a, o); };
  auto rdf = [&](uint32_t a, float& o) { return mem.ReadF32(a, o); };

  std::vector<ShiftCrowdSpectatorState> specs;
  uint64_t hash1 = 0u;
  CHECK(ReadFm3Crowds(kPres, /*neg_z=*/false, rd32, rd16, rd8, rdf, specs, hash1));
  CHECK(specs.size() == 1u);
  CHECK(Near(specs[0].pos[0], 101.5f));
  CHECK(Near(specs[0].pos[1], 10.5f));
  // Render-space Z (-25 + -2 = -27) maps to world-space +27 when neg_z=false (diag(1,1,-1,1)).
  CHECK(Near(specs[0].pos[2], 27.0f));
  CHECK(Near(specs[0].yaw_rad, -1.0f));
  CHECK(specs[0].crowd_class == 5u);
  CHECK(specs[0].model_seed == 7u);
  CHECK(specs[0].lm_rgb[0] == 200u && specs[0].lm_rgb[1] == 200u && specs[0].lm_rgb[2] == 200u);
  CHECK(hash1 != 0u);

  // neg_z=true cancels the render->world Z flip and updates hash deterministically.
  uint64_t hash2 = 0u;
  CHECK(ReadFm3Crowds(kPres, /*neg_z=*/true, rd32, rd16, rd8, rdf, specs, hash2));
  CHECK(specs.size() == 1u);
  CHECK(Near(specs[0].pos[2], -27.0f));
  CHECK(Near(specs[0].yaw_rad, 1.0f));
  CHECK(hash2 != hash1);

  // NC-C5-1: wrong vtable fails cleanly.
  mem.WriteBeU32(kCrowd, 0xDEADBEEFu);
  CHECK(!ReadFm3Crowds(kPres, false, rd32, rd16, rd8, rdf, specs, hash2));
  CHECK(specs.empty());

  // NC-C5-1: PresentationPtrStore rejects stale frame age and track switches.
  Fm3PresentationPtrStore store;
  store.PublishMainView(kPres, 0x10005000u, /*track_gen=*/3u, /*frame_seq=*/100u);
  uint32_t p_out = 0u, v_out = 0u;
  CHECK(store.SnapshotForFrame(3u, 110u, p_out, v_out));
  CHECK(p_out == kPres && v_out == 0x10005000u);
  CHECK(!store.SnapshotForFrame(3u, 200u, p_out, v_out));  // stale > 30 frames
  CHECK(!store.SnapshotForFrame(4u, 110u, p_out, v_out));  // wrong track_gen
  store.InvalidateForTrackSwitch(4u);
  CHECK(!store.SnapshotForFrame(4u, 110u, p_out, v_out));
  return true;
}

bool TestAnimatedObjectsPositiveAndNegativeControls() {
  FakeGuestMem mem;
  constexpr uint32_t kPres = 0x11000000u;
  constexpr uint32_t kVec = 0x11010000u;
  constexpr uint32_t kAnimOk = 0x11020000u;
  constexpr uint32_t kAnimBadVtbl = 0x11030000u;
  constexpr uint32_t kAnimHidden = 0x11040000u;
  constexpr uint32_t kAnimNan = 0x11050000u;

  mem.WriteBeU32(kPres + kPresAnimVecBegin, kVec);
  mem.WriteBeU32(kPres + kPresAnimVecEnd, kVec + 16u);
  mem.WriteBeU32(kVec + 0u, kAnimOk);
  mem.WriteBeU32(kVec + 4u, kAnimBadVtbl);
  mem.WriteBeU32(kVec + 8u, kAnimHidden);
  mem.WriteBeU32(kVec + 12u, kAnimNan);

  auto write_mat = [&](uint32_t base, const float m[16]) {
    for (uint32_t i = 0u; i < 16u; ++i) {
      mem.WriteBeF32(base + kAnimModelWorldMatrix + i * 4u, m[i]);
    }
  };
  const float id_pos[16] = {
      1.0f, 0.0f, 0.0f, 0.0f,
      0.0f, 1.0f, 0.0f, 0.0f,
      0.0f, 0.0f, 1.0f, 0.0f,
      42.0f, 15.5f, -88.0f, 1.0f,
  };

  // Valid animated object
  mem.WriteBeU32(kAnimOk, kAnimModelVtable);
  mem.WriteBeU32(kAnimOk + kAnimModelResourcePtr, 0x12345000u);
  mem.WriteU8(kAnimOk + kAnimModelVisibleFlag, 1u);
  write_mat(kAnimOk, id_pos);

  // NC-C5-4: wrong vtable
  mem.WriteBeU32(kAnimBadVtbl, 0x82000000u);
  mem.WriteBeU32(kAnimBadVtbl + kAnimModelResourcePtr, 0x12345000u);
  mem.WriteU8(kAnimBadVtbl + kAnimModelVisibleFlag, 1u);
  write_mat(kAnimBadVtbl, id_pos);

  // NC-C5-4: hidden (visible == 0)
  mem.WriteBeU32(kAnimHidden, kAnimModelVtable);
  mem.WriteBeU32(kAnimHidden + kAnimModelResourcePtr, 0x12345000u);
  mem.WriteU8(kAnimHidden + kAnimModelVisibleFlag, 0u);
  write_mat(kAnimHidden, id_pos);

  // NC-C5-4: NaN matrix element
  float nan_m[16];
  std::memcpy(nan_m, id_pos, sizeof(nan_m));
  nan_m[12] = std::nanf("");
  mem.WriteBeU32(kAnimNan, kAnimModelVtable);
  mem.WriteBeU32(kAnimNan + kAnimModelResourcePtr, 0x12345000u);
  mem.WriteU8(kAnimNan + kAnimModelVisibleFlag, 1u);
  write_mat(kAnimNan, nan_m);

  auto rd32 = [&](uint32_t a, uint32_t& o) { return mem.ReadU32(a, o); };
  auto rd8 = [&](uint32_t a, uint8_t& o) { return mem.ReadU8(a, o); };
  auto rdf = [&](uint32_t a, float& o) { return mem.ReadF32(a, o); };

  std::vector<ShiftAnimatedObjectState> objs;
  CHECK(ReadFm3AnimatedObjects(kPres, /*neg_z=*/false, 12.5f, rd32, rd8, rdf, objs));
  CHECK(objs.size() == 1u);
  CHECK(Near(float(objs[0].pos[0]), 42.0f));
  CHECK(Near(float(objs[0].pos[1]), 15.5f));
  CHECK(Near(float(objs[0].pos[2]), -88.0f));
  CHECK(objs[0].instance_id == (uint64_t(kAnimOk) << 16u));
  CHECK((objs[0].flags & SHIFT_ANIM_OBJ_FLAG_EXACT_XFORM) != 0u);
  CHECK((objs[0].flags & SHIFT_ANIM_OBJ_FLAG_AFFINE_3X4) != 0u);
  CHECK(Near(objs[0].quat[3], 1.0f, 1e-4f));
  return true;
}

bool TestParticlesPositiveAndNegativeControls() {
  FakeGuestMem mem;
  constexpr uint32_t kPres = 0x12000000u;
  constexpr uint32_t kPart = 0x12010000u;
  constexpr uint32_t kSmokeArr = 0x12020000u;
  constexpr uint32_t kSparksArr = 0x12030000u;
  constexpr uint32_t kGlassArr = 0x12040000u;

  auto rd32 = [&](uint32_t a, uint32_t& o) { return mem.ReadU32(a, o); };
  auto rd16 = [&](uint32_t a, uint16_t& o) { return mem.ReadU16(a, o); };
  auto rd8 = [&](uint32_t a, uint8_t& o) { return mem.ReadU8(a, o); };
  auto rdf = [&](uint32_t a, float& o) { return mem.ReadF32(a, o); };

  auto write_msvc_str = [&](uint32_t addr, const char* s, uint32_t heap_buf = 0u) {
    const uint32_t len = static_cast<uint32_t>(std::strlen(s));
    mem.WriteBeU32(addr + 0u, 0u);
    if (heap_buf != 0u || len >= 16u) {
      const uint32_t dst = heap_buf != 0u ? heap_buf : (addr + 0x100u);
      mem.WriteBeU32(addr + 4u, dst);
      for (uint32_t i = 0u; i <= len; ++i) mem.WriteU8(dst + i, static_cast<uint8_t>(s[i]));
      mem.WriteBeU32(addr + 20u, len);
      mem.WriteBeU32(addr + 24u, std::max<uint32_t>(31u, len));
    } else {
      for (uint32_t i = 0u; i <= len; ++i) mem.WriteU8(addr + 4u + i, static_cast<uint8_t>(s[i]));
      mem.WriteBeU32(addr + 20u, len);
      mem.WriteBeU32(addr + 24u, 15u);
    }
  };

  auto write_new_particle = [&](uint32_t ring_base, uint32_t slot, float x, float y, float z,
                                float vx, float vy, float vz, float life, float rem, float size,
                                float angle, uint8_t alive, uint8_t lod_fade) {
    const uint32_t pa = ring_base + slot * kParticleNewStride;
    mem.WriteBeF32(pa + 0u, x);
    mem.WriteBeF32(pa + 4u, y);
    mem.WriteBeF32(pa + 8u, z);
    mem.WriteBeF32(pa + 12u, 1.0f);
    mem.WriteBeU16(pa + kParticleNewVelF16 + 0u, FloatToHalf(vx));
    mem.WriteBeU16(pa + kParticleNewVelF16 + 2u, FloatToHalf(vy));
    mem.WriteBeU16(pa + kParticleNewVelF16 + 4u, FloatToHalf(vz));
    mem.WriteBeU16(pa + kParticleNewVelF16 + 6u, 0u);
    mem.WriteBeU16(pa + kParticleNewLifeF16, FloatToHalf(life));
    mem.WriteBeU16(pa + kParticleNewRemLifeF16, FloatToHalf(rem));
    mem.WriteBeU16(pa + kParticleNewSizeF16, FloatToHalf(size));
    mem.WriteBeU16(pa + kParticleNewAngleF16, FloatToHalf(angle));
    mem.WriteU8(pa + kParticleNewAlive, alive);
    mem.WriteU8(pa + kParticleNewLodFade, lod_fade);
  };

  // --- Part 1: Retail FM3 CParticleSystemNew (+16 RB-tree, +368 use_new=1) ---
  mem.WriteBeU32(kPres + kPresParticlePtr, kPart);
  mem.WriteBeU32(kPart, kParticlePresR1DerivedVtable);
  mem.WriteU8(kPart + kParticleUseNewFlag, 1u);
  mem.WriteU8(kParticleVoxelCullFlagAddr, 1u);  // voxel overdraw culling ON

  // Populate legacy classic Smoke array too — NC-R3-4 proves use_new==1 ignores dead classic arrays!
  const uint32_t smoke_sys = kPart + kParticleSmokeOffset;
  mem.WriteBeU32(smoke_sys, kParticleSmokeVtable);
  mem.WriteBeU32(smoke_sys + kParticleSysArrayPtr, kSmokeArr);
  mem.WriteBeU32(smoke_sys + kParticleSysLiveCount, 3u);
  auto write_smoke = [&](uint32_t idx, float x, float y, float z, float age, float life,
                         float diameter, float rot, uint32_t cfg, float car_vx, float car_vy) {
    const uint32_t pa = kSmokeArr + idx * kParticleSmokeStride;
    mem.WriteBeF32(pa + 0u, x);
    mem.WriteBeF32(pa + 4u, y);
    mem.WriteBeF32(pa + 8u, z);
    mem.WriteBeF32(pa + 16u, 0.0f);
    mem.WriteBeF32(pa + 20u, 1.0f);
    mem.WriteBeF32(pa + 24u, 0.0f);
    mem.WriteBeF32(pa + 32u, age);
    mem.WriteBeF32(pa + 36u, life);
    mem.WriteBeF32(pa + 40u, diameter);
    mem.WriteBeU32(pa + 48u, cfg);
    mem.WriteBeF32(pa + 60u, rot);
    mem.WriteBeF32(pa + 64u, car_vx);
    mem.WriteBeF32(pa + 68u, car_vy);
  };
  write_smoke(0u, 1.0f, 2.0f, 3.0f, 0.2f, 2.0f, 1.6f, 0.75f, 1u, 99.0f, 99.0f);
  write_smoke(1u, 4.0f, 2.0f, 3.0f, 0.4f, 1.5f, 0.8f, -0.5f, 2u, 0.0f, 0.0f);
  write_smoke(2u, 5.0f, 2.0f, 3.0f, 2.5f, 2.0f, 1.0f, 0.0f, 1u, 0.0f, 0.0f);  // expired

  // Build 4-node RB-tree (head sentinel + TireSmoke, Sparks1, Glass1, ModeledNullsub)
  constexpr uint32_t kHead = 0x12050000u;
  constexpr uint32_t kN1 = 0x12050100u;  // root: "Sparks1" (Line renderer)
  constexpr uint32_t kN2 = 0x12050200u;  // left: "Glass1" (Std renderer, 0.01m half-extent)
  constexpr uint32_t kN3 = 0x12050300u;  // right: "TireSmoke" (Std renderer, wrapped ring + NCs)
  constexpr uint32_t kN4 = 0x12050400u;  // right->right: "CarDebris_Frame" (Modeled nullsub -> skipped)

  constexpr uint32_t kEmSparks = 0x12060000u;
  constexpr uint32_t kEmGlass = 0x12060200u;
  constexpr uint32_t kEmSmoke = 0x12060400u;
  constexpr uint32_t kEmDebris = 0x12060600u;

  constexpr uint32_t kRendStd = 0x12070000u;
  constexpr uint32_t kRendLine = 0x12070100u;
  constexpr uint32_t kRendMod = 0x12070200u;
  mem.WriteBeU32(kRendStd, kParticleStdRendererVtable);
  mem.WriteBeU32(kRendLine, kParticleLineRendererVtable);
  mem.WriteBeU32(kRendMod, 0x820FBA64u);  // CModeledParticleRenderer (nullsub Render)

  constexpr uint32_t kRingSparks = 0x12080000u;
  constexpr uint32_t kRingGlass = 0x12082000u;
  constexpr uint32_t kRingSmoke = 0x12084000u;
  constexpr uint32_t kRingDebris = 0x12086000u;

  const uint32_t sys_new = kPart + kParticleSysNewOffset;
  mem.WriteBeU32(sys_new + kParticleSysNewTreeHead, kHead);
  mem.WriteBeU32(sys_new + kParticleSysNewTreeSize, 4u);

  // Sentinel head: left=kN2 (begin), parent=kN1 (root), right=kN4, is_nil=1
  mem.WriteBeU32(kHead + kParticleNodeLeft, kN2);
  mem.WriteBeU32(kHead + kParticleNodeParent, kN1);
  mem.WriteBeU32(kHead + kParticleNodeRight, kN4);
  mem.WriteU8(kHead + kParticleNodeIsNil, 1u);

  // kN1 ("Sparks1"): left=kN2, parent=kHead, right=kN3
  mem.WriteBeU32(kN1 + kParticleNodeLeft, kN2);
  mem.WriteBeU32(kN1 + kParticleNodeParent, kHead);
  mem.WriteBeU32(kN1 + kParticleNodeRight, kN3);
  write_msvc_str(kN1 + kParticleNodeKeyStr, "Sparks1");
  mem.WriteBeU32(kN1 + kParticleNodeEmitterPtr, kEmSparks);
  mem.WriteU8(kN1 + kParticleNodeIsNil, 0u);

  // kN2 ("Glass1"): left=kHead, parent=kN1, right=kHead
  mem.WriteBeU32(kN2 + kParticleNodeLeft, kHead);
  mem.WriteBeU32(kN2 + kParticleNodeParent, kN1);
  mem.WriteBeU32(kN2 + kParticleNodeRight, kHead);
  write_msvc_str(kN2 + kParticleNodeKeyStr, "Glass1");
  mem.WriteBeU32(kN2 + kParticleNodeEmitterPtr, kEmGlass);
  mem.WriteU8(kN2 + kParticleNodeIsNil, 0u);

  // kN3 ("TireSmoke"): left=kHead, parent=kN1, right=kN4
  mem.WriteBeU32(kN3 + kParticleNodeLeft, kHead);
  mem.WriteBeU32(kN3 + kParticleNodeParent, kN1);
  mem.WriteBeU32(kN3 + kParticleNodeRight, kN4);
  write_msvc_str(kN3 + kParticleNodeKeyStr, "TireSmoke");
  mem.WriteBeU32(kN3 + kParticleNodeEmitterPtr, kEmSmoke);
  mem.WriteU8(kN3 + kParticleNodeIsNil, 0u);

  // kN4 ("CarDebris_Frame", heap SSO >= 16): left=kHead, parent=kN3, right=kHead
  mem.WriteBeU32(kN4 + kParticleNodeLeft, kHead);
  mem.WriteBeU32(kN4 + kParticleNodeParent, kN3);
  mem.WriteBeU32(kN4 + kParticleNodeRight, kHead);
  write_msvc_str(kN4 + kParticleNodeKeyStr, "CarDebris_Frame", 0x12050800u);
  mem.WriteBeU32(kN4 + kParticleNodeEmitterPtr, kEmDebris);
  mem.WriteU8(kN4 + kParticleNodeIsNil, 0u);

  // Emitter 1: Glass1 (1 valid shard, half-extent 0.01m)
  mem.WriteBeU32(kEmGlass + kParticleEmitterRendererPtr, kRendStd);
  mem.WriteBeU32(kEmGlass + kParticleEmitterRingData, kRingGlass);
  mem.WriteBeU32(kEmGlass + kParticleEmitterRingHead, 0u);
  mem.WriteBeU32(kEmGlass + kParticleEmitterRingCap, 8u);
  mem.WriteBeU32(kEmGlass + kParticleEmitterRingCount, 1u);
  write_new_particle(kRingGlass, 0u, 20.0f, 1.2f, -15.0f, 1.0f, 2.0f, -3.0f,
                     6.0f, 5.5f, 0.01f, 0.25f, /*alive=*/1u, /*lod_fade=*/255u);

  // Emitter 2: Sparks1 (Line renderer — lod_fade==0 must NOT cull Line particles!)
  mem.WriteBeU32(kEmSparks + kParticleEmitterRendererPtr, kRendLine);
  mem.WriteBeU32(kEmSparks + kParticleEmitterRingData, kRingSparks);
  mem.WriteBeU32(kEmSparks + kParticleEmitterRingHead, 0u);
  mem.WriteBeU32(kEmSparks + kParticleEmitterRingCap, 8u);
  mem.WriteBeU32(kEmSparks + kParticleEmitterRingCount, 2u);
  write_new_particle(kRingSparks, 0u, 10.0f, 0.5f, 4.0f, 5.0f, 3.0f, -2.0f,
                     0.65f, 0.40f, 0.07f, 0.0f, /*alive=*/1u, /*lod_fade=*/0u);
  // NC-R3-3: expired remaining life <= 0 skipped
  write_new_particle(kRingSparks, 1u, 11.0f, 0.5f, 4.0f, 5.0f, 3.0f, -2.0f,
                     0.65f, 0.0f, 0.07f, 0.0f, /*alive=*/1u, /*lod_fade=*/255u);

  // Emitter 3: TireSmoke (wrapped ring: cap=4, head=3, count=4 -> slots 3,0,1,2)
  mem.WriteBeU32(kEmSmoke + kParticleEmitterRendererPtr, kRendStd);
  mem.WriteBeU32(kEmSmoke + kParticleEmitterRingData, kRingSmoke);
  mem.WriteBeU32(kEmSmoke + kParticleEmitterRingHead, 3u);
  mem.WriteBeU32(kEmSmoke + kParticleEmitterRingCap, 4u);
  mem.WriteBeU32(kEmSmoke + kParticleEmitterRingCount, 4u);
  // slot 3: valid puff (life=1.2, rem=0.9 -> age_sec=0.3, half-extent=0.74m)
  write_new_particle(kRingSmoke, 3u, 1.0f, 0.3f, 8.0f, 0.5f, 1.0f, -1.5f,
                     1.2f, 0.9f, 0.74f, 1.25f, /*alive=*/1u, /*lod_fade=*/255u);
  // slot 0 (wrapped!): NC-R3-1 alive==0 skipped
  write_new_particle(kRingSmoke, 0u, 2.0f, 0.3f, 8.0f, 0.0f, 1.0f, 0.0f,
                     1.2f, 0.8f, 0.74f, 0.0f, /*alive=*/0u, /*lod_fade=*/255u);
  // slot 1: NC-R3-2 voxel-culled lod_fade==0 skipped when voxel_cull==1
  write_new_particle(kRingSmoke, 1u, 3.0f, 0.3f, 8.0f, 0.0f, 1.0f, 0.0f,
                     1.2f, 0.7f, 0.74f, 0.0f, /*alive=*/1u, /*lod_fade=*/0u);
  // slot 2: NC-R3-3 NaN fp16 size skipped
  write_new_particle(kRingSmoke, 2u, 4.0f, 0.3f, 8.0f, 0.0f, 1.0f, 0.0f,
                     1.2f, 0.6f, 0.5f, 0.0f, /*alive=*/1u, /*lod_fade=*/255u);
  mem.WriteBeU16(kRingSmoke + 2u * kParticleNewStride + kParticleNewSizeF16, 0x7E00u);

  // Emitter 4: Modeled nullsub renderer -> NC-R3-7 skipped cleanly
  mem.WriteBeU32(kEmDebris + kParticleEmitterRendererPtr, kRendMod);
  mem.WriteBeU32(kEmDebris + kParticleEmitterRingData, kRingDebris);
  mem.WriteBeU32(kEmDebris + kParticleEmitterRingHead, 0u);
  mem.WriteBeU32(kEmDebris + kParticleEmitterRingCap, 4u);
  mem.WriteBeU32(kEmDebris + kParticleEmitterRingCount, 1u);
  write_new_particle(kRingDebris, 0u, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f,
                     1.0f, 0.5f, 0.2f, 0.0f, 1u, 255u);

  std::vector<ShiftParticleEmitterState> emitters;
  std::vector<ShiftParticleState> particles;
  uint64_t hash_pos_z = 0u;
  CHECK(ReadFm3Particles(kPres, /*neg_z=*/false, rd32, rd16, rd8, rdf, emitters, particles, hash_pos_z));
  // In-order RB-tree yields Glass1 (1), Sparks1 (1), TireSmoke (1) -> 3 emitters, 3 particles!
  CHECK(emitters.size() == 3u);
  CHECK(particles.size() == 3u);
  CHECK(hash_pos_z != 0u);
  CHECK(std::string(emitters[0].effect_name) == "Glass1");
  CHECK(std::string(emitters[1].effect_name) == "Sparks1");
  CHECK(std::string(emitters[2].effect_name) == "TireSmoke");
  // Glass1 preserves exact 0.01m half-extent & age_sec = life - rem = 0.5s
  CHECK(Near(particles[0].size_x, 0.01f, 2e-3f));
  CHECK(Near(particles[0].age_sec, 0.5f, 2e-2f));
  CHECK(Near(particles[0].pos[2], -15.0f, 1e-3f));
  // Sparks1 (Line) survives lod_fade==0 and decodes fp16 vel
  CHECK(Near(particles[1].vel[0], 5.0f, 5e-2f));
  CHECK(Near(particles[1].age_sec, 0.25f, 2e-2f));
  // TireSmoke wrapped slot 3: age_sec = 1.2 - 0.9 = 0.3s, half-extent 0.74m, angle 1.25 rad
  CHECK(Near(particles[2].size_x, 0.74f, 2e-2f));
  CHECK(Near(particles[2].age_sec, 0.30f, 2e-2f));
  CHECK(Near(particles[2].rotation_rad, 1.25f, 2e-2f));
  CHECK(Near(particles[2].pos[2], 8.0f, 1e-3f));

  // Verify neg_z=true negates world Z & vel Z (matching view+16 / CPhysicsBody).
  uint64_t hash_neg_z = 0u;
  CHECK(ReadFm3Particles(kPres, /*neg_z=*/true, rd32, rd16, rd8, rdf, emitters, particles, hash_neg_z));
  CHECK(particles.size() == 3u);
  CHECK(Near(particles[0].pos[2], 15.0f, 1e-3f));
  CHECK(Near(particles[2].pos[2], -8.0f, 1e-3f));
  CHECK(Near(particles[2].vel[2], 1.5f, 5e-2f));
  CHECK(hash_neg_z != hash_pos_z);

  // NC-R3-2 converse: disabling global voxel cull lets TireSmoke slot 1 (lod_fade==0) pass!
  mem.WriteU8(kParticleVoxelCullFlagAddr, 0u);
  CHECK(ReadFm3Particles(kPres, false, rd32, rd16, rd8, rdf, emitters, particles, hash_pos_z));
  CHECK(particles.size() == 4u);
  mem.WriteU8(kParticleVoxelCullFlagAddr, 1u);

  // Presentation_Unified always uses CParticleSystemNew even when +368 == 0!
  mem.WriteBeU32(kPart, kParticlePresUnifiedDerivedVtable);
  mem.WriteU8(kPart + kParticleUseNewFlag, 0u);
  CHECK(ReadFm3Particles(kPres, false, rd32, rd16, rd8, rdf, emitters, particles, hash_pos_z));
  CHECK(particles.size() == 3u);

  // NC-R3-6: corrupt RB-tree cycle terminates safely without hanging!
  mem.WriteBeU32(kN4 + kParticleNodeRight, kN1);
  CHECK(ReadFm3Particles(kPres, false, rd32, rd16, rd8, rdf, emitters, particles, hash_pos_z));
  mem.WriteBeU32(kN4 + kParticleNodeRight, kHead);

  // --- Part 2: Legacy classic fallback (Presentation_R1 + use_new == 0, NC-R3-5) ---
  mem.WriteBeU32(kPart, kParticlePresR1DerivedVtable);
  mem.WriteU8(kPart + kParticleUseNewFlag, 0u);

  const uint32_t sparks_sys = kPart + kParticleSparksOffset;
  mem.WriteBeU32(sparks_sys, kParticleSparksVtable);
  mem.WriteBeU32(sparks_sys + kParticleSysArrayPtr, kSparksArr);
  mem.WriteBeU32(sparks_sys + kParticleSysLiveCount, 2u);
  auto write_basic = [&](uint32_t base, uint32_t stride, uint32_t idx, float x, float age, float life) {
    const uint32_t pa = base + idx * stride;
    mem.WriteBeF32(pa + 0u, x);
    mem.WriteBeF32(pa + 4u, 0.5f);
    mem.WriteBeF32(pa + 8u, -4.0f);
    mem.WriteBeF32(pa + 16u, 2.0f);
    mem.WriteBeF32(pa + 20u, 3.0f);
    mem.WriteBeF32(pa + 24u, 0.0f);
    mem.WriteBeF32(pa + 32u, age);
    mem.WriteBeF32(pa + 36u, life);
  };
  write_basic(kSparksArr, kParticleSparksStride, 0u, 10.0f, 0.1f, 0.5f);
  write_basic(kSparksArr, kParticleSparksStride, 1u, std::nanf(""), 0.1f, 0.5f);

  const uint32_t glass_sys = kPart + kParticleGlassOffset;
  mem.WriteBeU32(glass_sys, kParticleGlassVtable);
  mem.WriteBeU32(glass_sys + kParticleSysArrayPtr, kGlassArr);
  mem.WriteBeU32(glass_sys + kParticleSysLiveCount, 1u);
  write_basic(kGlassArr, kParticleGlassStride, 0u, 20.0f, 0.05f, 1.0f);

  uint64_t hash_classic = 0u;
  CHECK(ReadFm3Particles(kPres, false, rd32, rd16, rd8, rdf, emitters, particles, hash_classic));
  CHECK(particles.size() == 4u);
  CHECK(emitters.size() == 4u);
  // Verify classic Smoke read +40 diameter (1.6 -> 0.8 half-extent) & +60 rot (0.75), NOT +64 car_vel (99.0)!
  CHECK(Near(particles[0].size_x, 0.8f, 1e-3f));
  CHECK(Near(particles[0].rotation_rad, 0.75f, 1e-3f));

  // Unverified CParticlePresentation vtable fails loudly.
  mem.WriteBeU32(kPart, 0xDEADBEEFu);
  CHECK(!ReadFm3Particles(kPres, false, rd32, rd16, rd8, rdf, emitters, particles, hash_classic));
  CHECK(particles.empty());
  return true;
}

bool TestSkidmarksWrapAndNegativeControls() {
  FakeGuestMem mem;
  constexpr uint32_t kSkid = kSkidMarksGlobal;
  constexpr uint32_t kVb = 0x13010000u;
  constexpr uint32_t kIb = 0x13060000u;

  mem.WriteBeU32(kSkid + kSkidVbPtr, kVb);
  mem.WriteBeU32(kSkid + kSkidIbPtr, kIb);

  auto write_vtx = [&](uint16_t vi, float x, float y, float z, float u, float v, uint32_t argb) {
    const uint32_t va = kVb + uint32_t(vi) * kSkidVertexStride;
    mem.WriteBeF32(va + 0u, x);
    mem.WriteBeF32(va + 4u, y);
    mem.WriteBeF32(va + 8u, z);
    mem.WriteBeF32(va + 12u, u);
    mem.WriteBeF32(va + 16u, v);
    mem.WriteBeF32(va + 20u, 0.0f);
    mem.WriteBeU32(va + 24u, argb);
  };
  auto write_quad_idx = [&](uint32_t ib_off, uint16_t i0, uint16_t i1, uint16_t i2, uint16_t i3) {
    mem.WriteBeU16(kIb + (ib_off + 0u) * 2u, i0);
    mem.WriteBeU16(kIb + (ib_off + 1u) * 2u, i1);
    mem.WriteBeU16(kIb + (ib_off + 2u) * 2u, i2);
    mem.WriteBeU16(kIb + (ib_off + 3u) * 2u, i3);
  };

  // Quad A (valid, placed at tail 15996..15999 before wrap)
  write_vtx(0u, 0.0f, 0.01f, 0.0f, 0.0f, 0.0f, 0xCC112233u);
  write_vtx(1u, 0.3f, 0.01f, 0.0f, 0.25f, 0.0f, 0xCC112233u);
  write_vtx(2u, 0.3f, 0.01f, 1.0f, 0.25f, 1.0f, 0xCC112233u);
  write_vtx(3u, 0.0f, 0.01f, 1.0f, 0.0f, 1.0f, 0xCC112233u);
  write_quad_idx(15996u, 0u, 1u, 2u, 3u);

  // Quad B (valid, placed at 0..3 after wrap)
  write_vtx(4u, 0.0f, 0.01f, 1.0f, 0.0f, 1.0f, 0xAA445566u);
  write_vtx(5u, 0.3f, 0.01f, 1.0f, 0.25f, 1.0f, 0xAA445566u);
  write_vtx(6u, 0.3f, 0.01f, 2.0f, 0.25f, 2.0f, 0xAA445566u);
  write_vtx(7u, 0.0f, 0.01f, 2.0f, 0.0f, 2.0f, 0xAA445566u);
  write_quad_idx(0u, 4u, 5u, 6u, 7u);

  // Quad C (NC-C5-2: stretched >10m edge, placed at 4..7)
  write_vtx(8u, 0.0f, 0.01f, 0.0f, 0.0f, 0.0f, 0xFFFFFFFFu);
  write_vtx(9u, 50.0f, 0.01f, 0.0f, 0.25f, 0.0f, 0xFFFFFFFFu);
  write_vtx(10u, 50.0f, 0.01f, 1.0f, 0.25f, 1.0f, 0xFFFFFFFFu);
  write_vtx(11u, 0.0f, 0.01f, 1.0f, 0.0f, 1.0f, 0xFFFFFFFFu);
  write_quad_idx(4u, 8u, 9u, 10u, 11u);

  // Quad D (NC-C5-2: invalid vertex index >= 9000, placed at 8..11)
  write_quad_idx(8u, 0u, 1u, 9001u, 3u);

  // Wrap case: ib_read = 15996, ib_write = 12, used_quads = 4.
  mem.WriteBeU32(kSkid + kSkidUsedQuads, 4u);
  mem.WriteBeU32(kSkid + kSkidIbRead, 15996u);
  mem.WriteBeU32(kSkid + kSkidIbWrite, 12u);

  auto rd32 = [&](uint32_t a, uint32_t& o) { return mem.ReadU32(a, o); };
  auto rd16 = [&](uint32_t a, uint16_t& o) { return mem.ReadU16(a, o); };
  auto rdf = [&](uint32_t a, float& o) { return mem.ReadF32(a, o); };

  std::vector<ShiftSkidQuadState> quads;
  uint64_t h1 = 0u;
  CHECK(ReadFm3Skidmarks(kSkid, /*neg_z=*/false, rd32, rd16, rdf, quads, h1));
  CHECK(quads.size() == 2u);
  CHECK(quads[0].v[0].argb == 0xCC112233u);
  CHECK(quads[1].v[0].argb == 0xAA445566u);
  CHECK(Near(quads[1].v[2].pos[2], 2.0f));
  CHECK(h1 != 0u);

  // NC-C5-2: used_quads == 0 emits 0 quads but still returns true (authoritative empty).
  mem.WriteBeU32(kSkid + kSkidUsedQuads, 0u);
  uint64_t h0 = 0u;
  CHECK(ReadFm3Skidmarks(kSkid, false, rd32, rd16, rdf, quads, h0));
  CHECK(quads.empty());
  CHECK(h0 != h1);
  return true;
}

bool TestDrivingLineAndNoLegacySkipHack() {
  FakeGuestMem mem;
  constexpr uint32_t kRd = 0x14000000u;
  constexpr uint32_t kAi = 0x14010000u;
  constexpr uint32_t kRl = 0x14020000u;
  constexpr uint32_t kArr = 0x14030000u;
  constexpr uint32_t kLut = 0x14080000u;
  constexpr uint32_t kN = 200u;

  mem.WriteBeU32(kRd + 0u, kAi);
  mem.WriteBeU32(kAi + kAiLineNumWaypoints, kN);
  const uint32_t xb = kArr + 0u * kN * 4u;
  const uint32_t zb = kArr + 1u * kN * 4u;
  const uint32_t yb = kArr + 2u * kN * 4u;
  const uint32_t xd = kArr + 3u * kN * 4u;
  const uint32_t zd = kArr + 4u * kN * 4u;
  const uint32_t yd = kArr + 5u * kN * 4u;
  const uint32_t lt = kArr + 6u * kN * 4u;
  mem.WriteBeU32(kAi + kAiLineXBase, xb);
  mem.WriteBeU32(kAi + kAiLineZBase, zb);
  mem.WriteBeU32(kAi + kAiLineYBase, yb);
  mem.WriteBeU32(kAi + kAiLineXDir, xd);
  mem.WriteBeU32(kAi + kAiLineZDir, zd);
  mem.WriteBeU32(kAi + kAiLineYDir, yd);
  mem.WriteBeU32(kAi + kAiLineLatT, lt);

  for (uint32_t i = 0u; i < kN; ++i) {
    mem.WriteBeF32(xb + i * 4u, 2.0f);
    mem.WriteBeF32(yb + i * 4u, 10.0f);
    mem.WriteBeF32(zb + i * 4u, float(i) * 3.0f);
    mem.WriteBeF32(xd + i * 4u, 1.0f);
    mem.WriteBeF32(yd + i * 4u, 0.0f);
    mem.WriteBeF32(zd + i * 4u, 0.0f);
    mem.WriteBeF32(lt + i * 4u, 0.5f);  // x = 2.5
    // First half high target speed (255 -> 60 m/s = safe), second half low (0 -> 10 m/s = brake)
    mem.WriteU8(kLut + i, (i < 60u) ? 255u : 0u);
  }

  mem.WriteBeU32(kRl + kRaceLineBrakingLut, kLut);
  mem.WriteBeF32(kRl + kRaceLineMaxSpeed, 60.0f);
  mem.WriteBeF32(kRl + kRaceLineMinSpeed, 10.0f);
  mem.WriteBeF32(kRl + kRaceLineCarSpeed, 40.0f);
  mem.WriteBeF32(kRl + kRaceLineLatOffset, 0.0f);
  mem.WriteBeF32(kRl + kRaceLineWpFrac, 0.0f);
  mem.WriteBeU32(kRl + kRaceLineCurWpIdx, 20u);
  mem.WriteBeU32(kRl + kRaceLineVisMode, 1u);  // Full

  auto rd32 = [&](uint32_t a, uint32_t& o) { return mem.ReadU32(a, o); };
  auto rd8 = [&](uint32_t a, uint8_t& o) { return mem.ReadU8(a, o); };
  auto rdf = [&](uint32_t a, float& o) { return mem.ReadF32(a, o); };

  std::vector<ShiftDrivingLineVertex> verts;
  CHECK(ReadFm3DrivingLine(kRd, kRl, /*neg_z=*/false, rd32, rd8, rdf, verts));
  CHECK(verts.size() == kRaceLineSegmentCount);
  CHECK(Near(verts[0].position[0], 2.5f));
  CHECK(Near(verts[0].position[1], 10.05f, 1e-3f));  // +0.05m hover
  CHECK(Near(std::hypot(verts[0].half_width[0], verts[0].half_width[2]), kRaceLineHalfWidthM, 1e-3f));
  CHECK(verts.back().arc_length_m > 100.0f);

  // Full mode: early seg (seg=13, wp=34, lut[39]=255 -> safe green: R < G)
  CHECK(verts[13].color_rgba[1] > verts[13].color_rgba[0]);
  // Braking seg (seg=30, wp=68, lut[73]=0 -> brake red: R > G)
  CHECK(verts[30].color_rgba[0] > verts[30].color_rgba[1]);

  // Braking-only mode (vis_mode == 2): safe segment alpha drops to 0 while braking stays > 0.
  mem.WriteBeU32(kRl + kRaceLineVisMode, 2u);
  CHECK(ReadFm3DrivingLine(kRd, kRl, false, rd32, rd8, rdf, verts));
  CHECK(verts.size() == kRaceLineSegmentCount);
  CHECK(verts[13].color_rgba[3] < 1e-3f);
  CHECK(verts[30].color_rgba[3] > 0.25f);

  // NC-C5-5: vis_mode == 0 (Off) emits 0 vertices cleanly.
  mem.WriteBeU32(kRl + kRaceLineVisMode, 0u);
  CHECK(ReadFm3DrivingLine(kRd, kRl, false, rd32, rd8, rdf, verts));
  CHECK(verts.empty());

  // NC-C5-5: invalid vis_mode == 99 fails cleanly.
  mem.WriteBeU32(kRl + kRaceLineVisMode, 99u);
  CHECK(!ReadFm3DrivingLine(kRd, kRl, false, rd32, rd8, rdf, verts));

  // NC-C5-5: verify scene_cull.cpp contains NO legacy Xenos crowd motion-skip hack.
#if defined(COBALT_SCENE_CULL_PATH)
  std::ifstream ifs(COBALT_SCENE_CULL_PATH);
  CHECK(ifs.good());
  std::ostringstream ss;
  ss << ifs.rdbuf();
  const std::string src = ss.str();
  CHECK(src.find("828878C0") == std::string::npos);
  CHECK(src.find("82881880") == std::string::npos);
  CHECK(src.find("82888F30") == std::string::npos);
#endif
  return true;
}

}  // namespace

int main() {
  if (!TestCrowdsPositiveAndNegativeControls()) return 1;
  if (!TestAnimatedObjectsPositiveAndNegativeControls()) return 2;
  if (!TestParticlesPositiveAndNegativeControls()) return 3;
  if (!TestSkidmarksWrapAndNegativeControls()) return 4;
  if (!TestDrivingLineAndNoLegacySkipHack()) return 5;
  std::printf("fm3_vfx_c5_tests: PASS (5 suites + NC-C5-1..5)\n");
  return 0;
}
