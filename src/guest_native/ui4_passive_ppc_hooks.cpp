// Opt-in passive FM3 UC v0.0.0.8 PPC observation hooks for Anark Gameface 4.0.7 (UI4):
//   - CUserInterface4::Render(passMode) (0x82701FA0; passMode==1 -> 512x288 DigitalGaugeTexture RTT)
//   - CFixedFunctionRendererX360 46-slot single-bank (VT=0x82002A04, gamma2_encode=false, 8 lights)
//   - COverlayRenderer (VT=0x820F58C4, 16B POS3+D3DCOLOR decl)
//   - CUI4PresentationRenderer::RenderViewToTexture (0x823225D8)
//
// Strictly gated behind cobalt_ui4_passive_capture (default: false).
// When disabled, every hook executes a single boolean check and immediately calls
// __imp__sub_XXXXXXXX with zero state mutation or runtime overhead.

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "native_renderer/ui4_bridge/ui4_passive_hooks.h"

namespace cobalt::guest_native::ui4_passive {
namespace {

using namespace cobalt::native_renderer::ui4_bridge;

// Verified FM3 UC v0.0.0.8 offsets (config/mod/fm3-symbols.toml):
constexpr uint32_t kUi4SingletonGlobalVa = 0x82C76C1Cu;  // *(CUserInterface4**)0x82C76C1C
constexpr uint32_t kUi4GaugeResolveResourceOffset = 152u;  // *(CUserInterface4 + 124 + 28) -> CTextureResource*
constexpr uint32_t kFfD3dDeviceOffset = 32u;               // *(CFixedFunctionRendererX360 + 32) -> IDirect3DDevice9*
constexpr uint32_t kFfSkipClearZOffset = 948u;             // *(u8*)(self + 948): set 1 by BeginRender, cleared by ClearZBuffer
constexpr uint32_t kD3dDevRenderTarget0Offset = 12448u;    // *(IDirect3DDevice9 + 12448) -> active IDirect3DSurface9* RT0
constexpr uint32_t kD3dDevPrimaryRt0Offset = 12736u;       // *(IDirect3DDevice9 + 12736) -> primary backbuffer RT0
constexpr uint32_t kD3dSurfaceSizeWordOffset = 36u;        // *(IDirect3DSurface9 + 36) -> packed w/h (sub_824B3E00)
constexpr uint32_t kFfLightCountOffset = 40u;              // CFixedFunctionRendererX360 + 40
constexpr uint32_t kFfLightsArrayOffset = 44u;             // 8 x 104B D3DLIGHT9 structs
constexpr uint32_t kFfWorldMatrixOffset = 1008u;           // 64B row-major float4x4
constexpr uint32_t kFfViewMatrixOffset = 1072u;            // 64B row-major float4x4
constexpr uint32_t kFfProjMatrixOffset = 1136u;            // 64B row-major float4x4
constexpr uint32_t kCtexHandleResourceOffset = 28u;        // *(TResourceHandle + 28) -> CTextureResource*
constexpr uint32_t kCtexResSourceKindOffset = 104u;        // CTextureResource + 104 (1 = file-backed VFS)
constexpr uint32_t kCtexResVfsPathOffset = 108u;           // CTextureResource + 108 (28B MSVC std::string)
constexpr uint32_t kCtexResCtextureOffset = 184u;          // CTextureResource + 184 -> CTexture*
constexpr uint32_t kCtexD3d9TexOffset = 4u;                // *(CTexture + 4) -> IDirect3DTexture9*
constexpr uint32_t kD3d9TexFetchW2Offset = 36u;            // Xenos fetch dword 2 (size.2d: width-1, height-1; sub_824AC6D0)
constexpr uint32_t kCMeshD3dVbOffset = 48u;                // CMesh + 48 embedded D3DVertexBuffer (stride 32)
constexpr uint32_t kCMeshSubsetStride = 36u;               // sizeof(CMeshSubset) in CMesh + 80 array
constexpr uint32_t kCMeshSubsetIbOffset = 4u;              // CMeshSubset + 4 embedded D3DIndexBuffer
constexpr uint32_t kOverlayViewportOffset = 108u;          // COverlayRenderer + 108 (24B D3DVIEWPORT9)
constexpr uint32_t kOverlayUseZOffset = 164u;              // COverlayRenderer + 164 u8 use_z_buffer
constexpr uint32_t kOverlayTransformOffset = 192u;         // COverlayRenderer + 192 (64B row-major M_c)
constexpr uint32_t kD3dDevRingPtrOffset = 48u;             // IDirect3DDevice9 + 48 current ring write ptr
constexpr uint32_t kD3dDevPendingRingPtrOffset = 13444u;   // IDirect3DDevice9 + 13444 EndVertices target

constexpr uint32_t kMaxUi4CaptureVerts = 16384u;
constexpr uint32_t kMaxUi4CaptureIndices = 65536u;
constexpr uint32_t kMaxOverlayCaptureVerts = 65536u;
constexpr uint32_t kOverlayScratchInitBytes = 262144u;     // 256 KiB guest scratch for elided BeginVertices
constexpr uint32_t kOverlayScratchMaxBytes = 1048576u;     // 1 MiB ceiling (65536 x 16B verts)

struct GuestBoundBuffers {
  uint32_t vb_va = 0u;
  uint32_t vb_stride = kFm3Ui4FfVertexStride;
  uint32_t ib_va = 0u;
};

struct ActiveRttPassContext {
  uint32_t pass_mode = kFm3Ui4PassModeMain;
  uint64_t rt_target_id = 0u;
  uint32_t rt_width = 0u;
  uint32_t rt_height = 0u;
};

struct CapturedOverlayBeginVertices {
  uint32_t vbuf_va = 0u;
  uint32_t d3d_prim_type = 0u;
  uint32_t vertex_count = 0u;
  uint32_t stride = 0u;
};

struct OverlayDrawCaptureScope {
  bool active = false;
  bool elide = false;
  uint32_t scratch_cursor = 0u;
  std::vector<CapturedOverlayBeginVertices> captures;
};

thread_local GuestBoundBuffers g_bound_bufs{};
thread_local ActiveRttPassContext g_active_pass{};
thread_local OverlayDrawCaptureScope g_overlay_scope{};
thread_local uint32_t g_overlay_scratch_va = 0u;
thread_local uint32_t g_overlay_scratch_cap = 0u;

inline uint8_t* SafeHostPtrWritable(uint8_t* base, uint32_t va, uint32_t size) noexcept {
  if (base == nullptr || va < 0x00010000u || size == 0u || va > 0xFFFFFFFFu - size) return nullptr;
  return base + va + rex::memory::detail::PhysicalHostOffset(va);
}

inline uint32_t EnsureOverlayScratchVa(uint32_t need_bytes) {
  if (need_bytes == 0u || need_bytes > kOverlayScratchMaxBytes) return 0u;
  if (g_overlay_scratch_va != 0u && g_overlay_scratch_cap >= need_bytes) {
    return g_overlay_scratch_va;
  }
  auto* ks = rex::system::kernel_state();
  auto* mem = ks ? ks->memory() : nullptr;
  if (mem == nullptr) return 0u;
  uint32_t alloc_sz = std::max(need_bytes, kOverlayScratchInitBytes);
  alloc_sz = std::min((alloc_sz + 4095u) & ~4095u, kOverlayScratchMaxBytes);
  const uint32_t new_va = mem->SystemHeapAlloc(alloc_sz, 0x20u);
  if (new_va == 0u) return 0u;
  if (g_overlay_scratch_va != 0u) {
    mem->SystemHeapFree(g_overlay_scratch_va);
  }
  g_overlay_scratch_va = new_va;
  g_overlay_scratch_cap = alloc_sz;
  return g_overlay_scratch_va;
}

inline bool IsPlausibleGuestVa(uint32_t va, uint32_t size) noexcept {
  if (va < 0x00010000u || size == 0u) return false;
  return va <= 0xFFFFFFFFu - size;
}

inline const uint8_t* SafeHostPtr(uint8_t* base, uint32_t va, uint32_t size) noexcept {
  if (base == nullptr || !IsPlausibleGuestVa(va, size)) return nullptr;
  return base + va + rex::memory::detail::PhysicalHostOffset(va);
}

inline uint8_t LoadU8(uint8_t* base, uint32_t va) noexcept {
  const auto* p = SafeHostPtr(base, va, 1u);
  return p != nullptr ? *p : 0u;
}

inline uint32_t LoadBe32(uint8_t* base, uint32_t va) noexcept {
  const auto* p = SafeHostPtr(base, va, 4u);
  if (p == nullptr) return 0u;
  uint32_t v = 0;
  std::memcpy(&v, p, sizeof(v));
  return std::byteswap(v);
}

inline float LoadBeF32(uint8_t* base, uint32_t va) noexcept {
  return std::bit_cast<float>(LoadBe32(base, va));
}

inline void UnpackU64ToTwoF32(uint64_t qword, float& hi_f32, float& lo_f32) noexcept {
  const uint32_t hi = static_cast<uint32_t>(qword >> 32);
  const uint32_t lo = static_cast<uint32_t>(qword & 0xFFFFFFFFu);
  hi_f32 = std::bit_cast<float>(hi);
  lo_f32 = std::bit_cast<float>(lo);
}

inline const uint8_t* SafePhysPtr(uint32_t phys_addr, uint32_t byte_count) noexcept {
  if (byte_count == 0u) return nullptr;
  const uint32_t masked = phys_addr & 0x1FFFFFFFu;
  if (masked == 0u || masked > 0x20000000u - byte_count) return nullptr;
  auto* ks = rex::system::kernel_state();
  auto* mem = ks ? ks->memory() : nullptr;
  if (mem == nullptr) return nullptr;
  return mem->TranslatePhysical<const uint8_t*>(masked);
}

// Reads a 28-byte Xbox 360 MSVC Dinkumware std::string starting at str_obj_va:
//   +0 4B alloc/header, +4..+19 SSO buf / +4 heap ptr, +20 len, +24 cap (<16 => SSO).
inline bool ReadGuestMsvcString28(uint8_t* base, uint32_t str_obj_va, std::string& out,
                                  size_t max_len = 256u) {
  out.clear();
  if (SafeHostPtr(base, str_obj_va, 28u) == nullptr) return false;
  const uint32_t len = LoadBe32(base, str_obj_va + 20u);
  const uint32_t cap = LoadBe32(base, str_obj_va + 24u);
  if (len == 0u || len > max_len) return false;
  const uint32_t src_va = (cap >= 16u) ? LoadBe32(base, str_obj_va + 4u) : (str_obj_va + 4u);
  const auto* sp = SafeHostPtr(base, src_va, len);
  if (sp == nullptr) return false;
  out.assign(reinterpret_cast<const char*>(sp), len);
  return true;
}

// Reads a 28-byte Xbox 360 MSVC Dinkumware std::wstring starting at wstr_obj_va:
//   +0 4B alloc/header, +4..+19 SSO buf / +4 heap ptr, +20 len, +24 cap (<8 => SSO).
inline bool ReadGuestMsvcWString28Be(uint8_t* base, uint32_t wstr_obj_va,
                                     std::vector<uint16_t>& out, size_t max_units = 512u) {
  out.clear();
  if (SafeHostPtr(base, wstr_obj_va, 28u) == nullptr) return false;
  const uint32_t len = LoadBe32(base, wstr_obj_va + 20u);
  const uint32_t cap = LoadBe32(base, wstr_obj_va + 24u);
  if (len == 0u || len > max_units) return false;
  const uint32_t src_va = (cap >= 8u) ? LoadBe32(base, wstr_obj_va + 4u) : (wstr_obj_va + 4u);
  const auto* sp = SafeHostPtr(base, src_va, len * 2u);
  if (sp == nullptr) return false;
  out.resize(len);
  std::memcpy(out.data(), sp, len * 2u);
  return true;
}

inline uint32_t PrimCountToVertexCount(uint32_t prim_type, uint32_t prim_count) noexcept {
  if (prim_count == 0u) return 0u;
  switch (prim_type) {
    case 1u: return prim_count;       // POINTLIST
    case 2u: return prim_count * 2u;  // LINELIST
    case 3u: return prim_count + 1u;  // LINESTRIP
    case 4u: return prim_count * 3u;  // TRIANGLELIST
    case 5u:                          // TRIANGLESTRIP
    case 6u: return prim_count + 2u;  // TRIANGLEFAN
    default: return prim_count * 3u;
  }
}

inline bool DecodeGuestVbVerticesBeToLe(uint8_t* base, uint32_t d3d_vb_va, uint32_t stride,
                                        uint32_t vertex_count, std::vector<uint8_t>& out_vb) {
  out_vb.clear();
  if (d3d_vb_va == 0u || vertex_count == 0u || vertex_count > kMaxUi4CaptureVerts) return false;
  if (stride < 32u || (stride & 3u) != 0u) stride = 32u;
  const uint32_t d0 = LoadBe32(base, d3d_vb_va + 24u);
  const uint32_t d1 = LoadBe32(base, d3d_vb_va + 28u);
  const uint32_t phys = d0 & 0xFFFFFFFCu;
  const uint32_t buf_bytes = (d1 & 0x00FFFFFFu) * 4u;
  const uint32_t need_bytes = vertex_count * stride;
  if (buf_bytes != 0u && need_bytes > buf_bytes) return false;
  const auto* src = SafePhysPtr(phys, need_bytes);
  if (src == nullptr) return false;
  return DecodeBigEndianVbToLe(src, need_bytes, stride, vertex_count, out_vb);
}

inline bool DecodeGuestIbIndicesBeToLe(uint8_t* base, uint32_t d3d_ib_va, uint32_t index_count,
                                       std::vector<uint8_t>& out_ib, bool& out_index32,
                                       uint32_t& out_max_idx) {
  out_ib.clear();
  out_index32 = false;
  out_max_idx = 0u;
  if (d3d_ib_va == 0u || index_count == 0u || index_count > kMaxUi4CaptureIndices) return false;
  const uint32_t phys = LoadBe32(base, d3d_ib_va + 24u);
  const uint32_t buf_bytes = LoadBe32(base, d3d_ib_va + 28u);
  const bool idx32 = (buf_bytes >= index_count * 4u) &&
                     ((LoadBe32(base, d3d_ib_va + 20u) & 0x80000000u) != 0u);
  const uint32_t elem = idx32 ? 4u : 2u;
  const uint32_t need_bytes = index_count * elem;
  if (buf_bytes != 0u && need_bytes > buf_bytes) return false;
  const auto* src = SafePhysPtr(phys, need_bytes);
  if (src == nullptr) return false;
  out_index32 = idx32;
  return DecodeBigEndianIbToLe(src, need_bytes, index_count, idx32, out_ib, out_max_idx);
}

// ============================================================================
// CUserInterface4::Render(passMode) (0x82701FA0)
// ============================================================================
// Verified FM3 UC sub_821F5DE8 + sub_82701FA0: CUserInterface4::Render runs on
// the UI/game thread and enqueues deferred commands into CRenderAdapterLink,
// while CFixedFunctionRendererX360 (0x827AE110..0x827AEBE0) executes on the
// Render thread. Therefore ObserveUi4RenderPre MUST NOT emit BEGIN_PASS/END_PASS
// or mutate the immediate viewport from the UI thread — it only publishes the
// authoritative DigitalGaugeTexture handle *(ui4 + 152) via lock-free atomic
// handoff for Render-thread pass classification in ObserveBeginRender/SetViewport.

uint64_t ResolveDigitalGaugeRtHandle(uint8_t* /*base*/) noexcept {
  return Ui4PassiveBridge::Instance().RegisteredDigitalGaugeRt();
}

void ObserveUi4RenderPre(PPCContext& ctx, uint8_t* base) {
  const uint32_t ui4_va = ctx.r3.u32;
  const uint32_t pass_mode = ctx.r4.u32;
  if (pass_mode == kFm3Ui4PassModeDigitalGaugeRtt) {
    // Verified sub_82701FA0: *(ui4 + 124 + 28) == *(ui4 + 152) is CTextureResource*.
    const uint32_t gauge_rt = LoadBe32(base, ui4_va + kUi4GaugeResolveResourceOffset);
    auto& bridge = Ui4PassiveBridge::Instance();
    bridge.SetRegisteredDigitalGaugeRt(static_cast<uint64_t>(gauge_rt));
    if (gauge_rt != 0u) {
      bridge.textures().RegisterRtt(static_cast<uint64_t>(gauge_rt),
                                    SHIFT_UI4_TEX_RTT_PRESENTATION, "DigitalGaugeTexture",
                                    /*is_srgb=*/kFm3Ui4Gamma2Encode,
                                    kFm3Ui4DigitalGaugeWidth, kFm3Ui4DigitalGaugeHeight);
    }
  }
}

void ObserveUi4RenderPost(uint32_t /*self_va*/, uint8_t* /*base*/) {
  // Pass boundaries are owned strictly by the Render thread (ObserveBeginRender/EndRender).
}

// ============================================================================
// CFixedFunctionRendererX360 (FM3 UC 46-slot single-bank, VT=0x82002A04)
// ============================================================================

void ObserveBeginRender(PPCContext& /*ctx*/, uint8_t* /*base*/) {
  auto& bridge = Ui4PassiveBridge::Instance();
  // Start every Render-thread pass as Main 1280x720; ObserveSetViewport (0x827AE010)
  // runs immediately after BeginRender on the same Render thread and promotes the
  // empty BEGIN_PASS to passMode==1 512x288 DigitalGaugeTexture RTT when FM3 binds
  // the 512x288 gauge viewport with a registered DigitalGaugeTexture handle.
  g_active_pass = {kFm3Ui4PassModeMain, 0u, 1280u, 720u};
  bridge.recorder().BeginRender(/*is_cmd=*/false, kFm3Ui4PassModeMain, 0u, 0u, 0u, 0u, 0u);
  // Seed verified retail D3DXEffect technique pass defaults (grid.fh1dump #1872..#1939)
  // because sub_827AE110 / sub_827AFB10 apply D3DRS_* through FX passes, bypassing vtbl[7].
  SeedFm3FixedFuncPassDefaults(bridge.recorder(), /*is_cmd=*/false);
  // Guarantee Main HUD passes always start with the full backbuffer viewport so a prior
  // 512x288 offscreen RTT pass can never clobber Main HUD scaling.
  bridge.recorder().SetViewport(/*is_cmd=*/false, 0.0f, 0.0f, 1280.0f, 720.0f, 0.0f, 1.0f);
}

void ObserveClearZBuffer(PPCContext& ctx, uint8_t* base) {
  // Verified FM3 UC sub_827ADE88 (vtable[1], +4): skips the 1st call after BeginRender
  // when *(u8*)(self+948) != 0, otherwise calls d3d_dev->Clear(z=0.0f, flags=0x10|(stencil?0x20:0)).
  const uint32_t self_va = ctx.r3.u32;
  const uint32_t d3d_dev = LoadBe32(base, self_va + kFfD3dDeviceOffset);
  const uint8_t skip_flag = LoadU8(base, self_va + kFfSkipClearZOffset);
  if (!ShouldEmitFm3ClearZBuffer(d3d_dev, skip_flag)) {
    return;
  }
  const bool clear_stencil = (ctx.r4.u32 & 0xFFu) != 0u;
  Ui4PassiveBridge::Instance().recorder().ClearDepth(/*is_cmd=*/false, 0.0f, clear_stencil, 0u);
}

void ObserveEndRender(PPCContext& /*ctx*/, uint8_t* /*base*/) {
  auto& bridge = Ui4PassiveBridge::Instance();
  if (g_active_pass.pass_mode == kFm3Ui4PassModeDigitalGaugeRtt) {
    bridge.EndDigitalGaugeRttPass(/*restore_w=*/1280.0f, /*restore_h=*/720.0f);
  } else {
    bridge.recorder().EndRender(/*is_cmd=*/false, g_active_pass.rt_target_id);
  }
  g_active_pass = {};
}

void ObserveSetRenderState(PPCContext& ctx, uint8_t* /*base*/) {
  Ui4PassiveBridge::Instance().recorder().SetRenderState(/*is_cmd=*/false, ctx.r4.u32, ctx.r5.u32);
}

void ObserveSetSamplerState(PPCContext& ctx, uint8_t* /*base*/) {
  Ui4PassiveBridge::Instance().recorder().SetSamplerState(/*is_cmd=*/false, ctx.r4.u32, ctx.r5.u32,
                                                          ctx.r6.u32);
}

void ObserveSetStreamSource(PPCContext& ctx, uint8_t* /*base*/) {
  const uint32_t vb_va = ctx.r5.u32;
  const uint32_t stride = (ctx.r7.u32 >= 16u && ctx.r7.u32 <= 256u)
                              ? ctx.r7.u32
                              : kFm3Ui4FfVertexStride;
  g_bound_bufs.vb_va = vb_va;
  g_bound_bufs.vb_stride = stride;
  Ui4PassiveBridge::Instance().recorder().SetStreamSource(/*is_cmd=*/false, vb_va, stride);
}

void ObserveSetIndices(PPCContext& ctx, uint8_t* /*base*/) {
  g_bound_bufs.ib_va = ctx.r4.u32;
  Ui4PassiveBridge::Instance().recorder().SetIndices(/*is_cmd=*/false, ctx.r4.u32);
}

void ObserveDrawIndexedPrimitive(PPCContext& ctx, uint8_t* base) {
  const uint32_t prim_type = ctx.r4.u32;
  const uint32_t prim_count = ctx.r5.u32;
  const uint32_t idx_count = PrimCountToVertexCount(prim_type, prim_count);
  std::vector<uint8_t> ib_bytes;
  std::vector<uint8_t> vb_bytes;
  bool idx32 = false;
  uint32_t max_idx = 0u;
  uint32_t vtx_count = 0u;
  if (DecodeGuestIbIndicesBeToLe(base, g_bound_bufs.ib_va, idx_count, ib_bytes, idx32, max_idx)) {
    const uint32_t need_verts = max_idx + 1u;
    if (DecodeGuestVbVerticesBeToLe(base, g_bound_bufs.vb_va, g_bound_bufs.vb_stride, need_verts,
                                    vb_bytes)) {
      vtx_count = need_verts;
    }
  }
  Ui4PassiveBridge::Instance().recorder().DrawIndexedPrimitiveWithGeometry(
      /*is_cmd=*/false, prim_type, 0u, 0u, prim_count, vtx_count, std::move(vb_bytes),
      vtx_count > 0u ? idx_count : 0u, idx32, std::move(ib_bytes));
}

void ObserveDrawPrimitive(PPCContext& ctx, uint8_t* base) {
  const uint32_t prim_type = ctx.r4.u32;
  const uint32_t prim_count = ctx.r5.u32;
  const uint32_t need_verts = PrimCountToVertexCount(prim_type, prim_count);
  std::vector<uint8_t> vb_bytes;
  uint32_t vtx_count = 0u;
  if (DecodeGuestVbVerticesBeToLe(base, g_bound_bufs.vb_va, g_bound_bufs.vb_stride, need_verts,
                                  vb_bytes)) {
    vtx_count = need_verts;
  }
  Ui4PassiveBridge::Instance().recorder().DrawPrimitiveWithGeometry(
      /*is_cmd=*/false, prim_type, 0u, prim_count, vtx_count, std::move(vb_bytes));
}

void ObserveDrawMesh(PPCContext& ctx, uint8_t* base) {
  // Verified FM3 UC sub_827AF6C0 -> sub_8270A980(r3=CMesh*, r4=d3d_dev, r5=subset_idx):
  //   CMesh +0  u32 vertex_count
  //   CMesh +4  u32 subset_count (0 => non-indexed DrawPrimitive(4, vertex_count/3))
  //   CMesh +48 embedded D3DVertexBuffer (stride 32B)
  //   CMesh +80 subsets[] ptr (stride 36B: +0 u32 index_count, +4 embedded D3DIndexBuffer)
  const uint32_t mesh_va = ctx.r4.u32;
  const uint32_t subset_idx = ctx.r5.u32;
  DecodedFm3CMeshHeader hdr{};
  if (mesh_va == 0u ||
      !DecodeFm3BigEndianCMeshHeader(SafeHostPtr(base, mesh_va, 84u), 84u, hdr)) {
    Ui4PassiveBridge::Instance().recorder().DrawMesh(/*is_cmd=*/false, mesh_va, subset_idx);
    return;
  }
  const uint32_t vb_va = mesh_va + kCMeshD3dVbOffset;
  std::vector<uint8_t> vb_bytes;
  std::vector<uint8_t> ib_bytes;
  if (subset_idx == 0u && hdr.subset_count == 0u) {
    uint32_t vtx_count = 0u;
    if (hdr.vertex_count > 0u &&
        DecodeGuestVbVerticesBeToLe(base, vb_va, kFm3Ui4FfVertexStride, hdr.vertex_count,
                                    vb_bytes)) {
      vtx_count = hdr.vertex_count;
    }
    Ui4PassiveBridge::Instance().recorder().DrawMeshWithGeometry(
        /*is_cmd=*/false, mesh_va, 0u, subset_idx, hdr.vertex_count / 3u, vtx_count,
        std::move(vb_bytes), 0u, false, {});
    return;
  }
  uint32_t ib_va = 0u;
  uint32_t idx_count = 0u;
  uint32_t vtx_count = 0u;
  bool idx32 = false;
  if (subset_idx < hdr.subset_count && hdr.subsets_ptr != 0u) {
    const uint32_t subset_va = hdr.subsets_ptr + subset_idx * kCMeshSubsetStride;
    if (SafeHostPtr(base, subset_va, kCMeshSubsetStride) != nullptr) {
      const uint32_t raw_idx_count = LoadBe32(base, subset_va);
      ib_va = subset_va + kCMeshSubsetIbOffset;
      uint32_t max_idx = 0u;
      if (raw_idx_count > 0u &&
          DecodeGuestIbIndicesBeToLe(base, ib_va, raw_idx_count, ib_bytes, idx32, max_idx)) {
        const uint32_t need_verts = max_idx + 1u;
        if (DecodeGuestVbVerticesBeToLe(base, vb_va, kFm3Ui4FfVertexStride, need_verts,
                                        vb_bytes)) {
          vtx_count = need_verts;
          idx_count = raw_idx_count;
        }
      }
    }
  }
  Ui4PassiveBridge::Instance().recorder().DrawMeshWithGeometry(
      /*is_cmd=*/false, mesh_va, ib_va, subset_idx, idx_count / 3u, vtx_count,
      std::move(vb_bytes), idx_count, idx32, std::move(ib_bytes));
}

void ObserveResetLights(PPCContext& /*ctx*/, uint8_t* /*base*/) {
  Ui4PassiveBridge::Instance().recorder().ResetLights(/*is_cmd=*/false);
}

void ObserveAddLightPost(uint32_t self_va, uint8_t* base) {
  const uint32_t count = LoadBe32(base, self_va + kFfLightCountOffset);
  if (count == 0u || count > kFm3Ui4MaxLights) return;
  const uint32_t light_va = self_va + kFfLightsArrayOffset + (count - 1u) * 104u;
  DecodedGuestLight9 light{};
  if (DecodeBigEndianLight9(SafeHostPtr(base, light_va, 104u), 104u, light)) {
    Ui4PassiveBridge::Instance().recorder().AddLight(
        /*is_cmd=*/false, light.light_type, light.diffuse, light.specular, light.ambient,
        light.pos, light.dir, light.falloff, light.atten, light.theta, light.phi,
        /*bypass_srgb_decode=*/!kFm3Ui4Gamma2Encode);
  }
}

void ObserveSetMaterial(PPCContext& ctx, uint8_t* base) {
  // Verified FM3 UC sub_827AF950 by-value D3DMATERIAL9 layout:
  //   r4..r5 = Diffuse[4], r6..r7 = Ambient[4], r8..r9 = Specular[4],
  //   r10 + *(r1+88..95) = Emissive[4], *(r1+96) = Power, f1 = opacity,
  //   *(u8*)(r1+111) = spec_enabled, v1.xy = blur_step.
  float diffuse[4]{};
  float ambient[4]{};
  float specular[4]{};
  float emissive[4]{};
  UnpackU64ToTwoF32(ctx.r4.u64, diffuse[0], diffuse[1]);
  UnpackU64ToTwoF32(ctx.r5.u64, diffuse[2], diffuse[3]);
  UnpackU64ToTwoF32(ctx.r6.u64, ambient[0], ambient[1]);
  UnpackU64ToTwoF32(ctx.r7.u64, ambient[2], ambient[3]);
  UnpackU64ToTwoF32(ctx.r8.u64, specular[0], specular[1]);
  UnpackU64ToTwoF32(ctx.r9.u64, specular[2], specular[3]);
  UnpackU64ToTwoF32(ctx.r10.u64, emissive[0], emissive[1]);
  emissive[2] = LoadBeF32(base, ctx.r1.u32 + 88u);
  emissive[3] = LoadBeF32(base, ctx.r1.u32 + 92u);
  const float spec_power = LoadBeF32(base, ctx.r1.u32 + 96u);
  const float opacity = static_cast<float>(ctx.f1.f64);
  const bool spec_enabled = LoadU8(base, ctx.r1.u32 + 111u) != 0u;
  const float blur_step[2] = {ctx.v1.f32[0], ctx.v1.f32[1]};
  Ui4PassiveBridge::Instance().recorder().SetMaterial(
      /*is_cmd=*/false, ambient, diffuse, emissive, specular, spec_power, opacity, blur_step,
      spec_enabled, /*bypass_srgb_decode=*/!kFm3Ui4Gamma2Encode);
}

void ObserveSetTexture(PPCContext& ctx, uint8_t* base) {
  const uint32_t stage = ctx.r4.u32;
  const uint32_t handle_va = ctx.r5.u32;
  if (handle_va == 0u) {
    Ui4PassiveBridge::Instance().recorder().SetTexture(/*is_cmd=*/false, stage, 0u, false);
    return;
  }
  const uint32_t res_va = LoadBe32(base, handle_va + kCtexHandleResourceOffset);
  std::string vfs_path;
  uint16_t tex_w = 0u;
  uint16_t tex_h = 0u;
  if (res_va != 0u && SafeHostPtr(base, res_va, 188u) != nullptr) {
    // Verified sub_827859B8: CTextureResource +104 == 1 => file-backed 28B std::string at +108.
    if (LoadBe32(base, res_va + kCtexResSourceKindOffset) == 1u) {
      ReadGuestMsvcString28(base, res_va + kCtexResVfsPathOffset, vfs_path, 256u);
    }
    const uint32_t ctex_va = LoadBe32(base, res_va + kCtexResCtextureOffset);
    if (ctex_va != 0u && SafeHostPtr(base, ctex_va, 8u) != nullptr) {
      const uint32_t d3d9_va = LoadBe32(base, ctex_va + kCtexD3d9TexOffset);
      if (d3d9_va != 0u && SafeHostPtr(base, d3d9_va, kD3d9TexFetchW2Offset + 4u) != nullptr) {
        DecodeXenosTexFetchDimensions(LoadBe32(base, d3d9_va + kD3d9TexFetchW2Offset),
                                      tex_w, tex_h);
      }
    }
  }
  DecodedFm3TextureResource decoded{};
  if (res_va != 0u &&
      DecodeFm3BigEndianTextureResource(SafeHostPtr(base, res_va, 188u), 188u,
                                        vfs_path.empty() ? nullptr : vfs_path.c_str(),
                                        tex_w, tex_h, decoded)) {
    if (decoded.ready && decoded.ctexture_ptr != 0u) {
      Ui4PassiveBridge::Instance().textures().RegisterXds(
          static_cast<uint64_t>(res_va), decoded.path, /*is_srgb=*/kFm3Ui4Gamma2Encode,
          decoded.width, decoded.height);
    }
    Ui4PassiveBridge::Instance().recorder().SetTexture(/*is_cmd=*/false, stage,
                                                       static_cast<uint64_t>(res_va),
                                                       decoded.ready);
  } else {
    Ui4PassiveBridge::Instance().recorder().SetTexture(/*is_cmd=*/false, stage,
                                                       static_cast<uint64_t>(res_va), false);
  }
}

void ObserveClearTexture(PPCContext& ctx, uint8_t* /*base*/) {
  Ui4PassiveBridge::Instance().recorder().ClearTexture(/*is_cmd=*/false, ctx.r4.u32);
}

void ObserveClearTextures(PPCContext& /*ctx*/, uint8_t* /*base*/) {
  Ui4PassiveBridge::Instance().recorder().ClearTextures(/*is_cmd=*/false);
}

void ObserveSetTextureColorOp(PPCContext& ctx, uint8_t* /*base*/) {
  Ui4PassiveBridge::Instance().recorder().SetTextureColorOp(
      /*is_cmd=*/false, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

void ObserveSetTextureAlphaOp(PPCContext& ctx, uint8_t* /*base*/) {
  Ui4PassiveBridge::Instance().recorder().SetTextureAlphaOp(
      /*is_cmd=*/false, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

void ObserveSetTextureSaturation(PPCContext& ctx, uint8_t* /*base*/) {
  Ui4PassiveBridge::Instance().recorder().SetTextureSaturation(
      /*is_cmd=*/false, ctx.r4.u32, static_cast<float>(ctx.f1.f64));
}

void ObserveSetTextureTransform(PPCContext& ctx, uint8_t* base) {
  float m[16]{};
  UnpackU64ToTwoF32(ctx.r5.u64, m[0], m[1]);
  UnpackU64ToTwoF32(ctx.r6.u64, m[2], m[3]);
  UnpackU64ToTwoF32(ctx.r7.u64, m[4], m[5]);
  UnpackU64ToTwoF32(ctx.r8.u64, m[6], m[7]);
  UnpackU64ToTwoF32(ctx.r9.u64, m[8], m[9]);
  UnpackU64ToTwoF32(ctx.r10.u64, m[10], m[11]);
  m[12] = LoadBeF32(base, ctx.r1.u32 + 80u);
  m[13] = LoadBeF32(base, ctx.r1.u32 + 84u);
  m[14] = LoadBeF32(base, ctx.r1.u32 + 88u);
  m[15] = LoadBeF32(base, ctx.r1.u32 + 92u);
  Ui4PassiveBridge::Instance().recorder().SetTextureTransform(/*is_cmd=*/false, ctx.r4.u32, m);
}

void ObserveDrawText(PPCContext& ctx, uint8_t* base) {
  const uint32_t info_va = ctx.r4.u32;
  const auto* raw = SafeHostPtr(base, info_va, 120u);
  if (raw == nullptr) return;
  // Verified sub_827AE880 & sub_827A7D38:
  //   TextRenderInfo +0  = 28B MSVC std::string font_name (+4 SSO/ptr, +20 len, +24 cap)
  //   TextRenderInfo +28 = 28B MSVC std::wstring text     (+32 SSO/ptr, +48 len, +52 cap)
  std::string font_name;
  const bool has_font = ReadGuestMsvcString28(base, info_va + 0u, font_name, 128u);
  std::vector<uint16_t> utf16be;
  const bool has_text = ReadGuestMsvcWString28Be(base, info_va + 28u, utf16be, 512u);
  RecordedTextDraw td{};
  if (DecodeFm3BigEndianTextRenderInfo(raw, 120u, has_font ? font_name.c_str() : nullptr,
                                       has_text ? utf16be.data() : nullptr,
                                       has_text ? utf16be.size() : 0u, td)) {
    td.xy_offset[0] = static_cast<float>(ctx.f1.f64);
    td.xy_offset[1] = static_cast<float>(ctx.f2.f64);
    Ui4PassiveBridge::Instance().recorder().DrawText(/*is_cmd=*/false, td);
  }
}

void ObserveSetWorldPost(uint32_t self_va, uint8_t* base) {
  float m[16]{};
  if (DecodeBigEndianMat44(SafeHostPtr(base, self_va + kFfWorldMatrixOffset, 64u), 64u, m)) {
    Ui4PassiveBridge::Instance().recorder().SetWorldTransform(/*is_cmd=*/false, m);
  }
}

void ObserveSetViewPost(uint32_t self_va, uint8_t* base) {
  float m[16]{};
  if (DecodeBigEndianMat44(SafeHostPtr(base, self_va + kFfViewMatrixOffset, 64u), 64u, m)) {
    Ui4PassiveBridge::Instance().recorder().SetViewTransform(/*is_cmd=*/false, m);
  }
}

void ObserveSetProjPost(uint32_t self_va, uint8_t* base) {
  float m[16]{};
  if (DecodeBigEndianMat44(SafeHostPtr(base, self_va + kFfProjMatrixOffset, 64u), 64u, m)) {
    Ui4PassiveBridge::Instance().recorder().SetProjTransform(/*is_cmd=*/false, m);
  }
}

void ObserveSetViewport(PPCContext& ctx, uint8_t* base) {
  // Verified FM3 UC sub_82701FA0 (lines 79116-79128): CFixedFunctionRendererX360::SetViewport
  // (vtable[42], 0x827AE010) receives the 24-byte D3DVIEWPORT9 BY VALUE across r4/r5/r6:
  //   r4 = (X << 32) | Y, r5 = (Width << 32) | Height, r6 = (MinZ_bits << 32) | MaxZ_bits.
  // Also handle a guest pointer in r4 (>= 0x00010000) if any caller passes by pointer.
  float x = 0.0f;
  float y = 0.0f;
  float w = 0.0f;
  float h = 0.0f;
  float min_z = 0.0f;
  float max_z = 1.0f;

  const uint32_t bv_x = static_cast<uint32_t>(ctx.r4.u64 >> 32);
  const uint32_t bv_y = static_cast<uint32_t>(ctx.r4.u64 & 0xFFFFFFFFu);
  const uint32_t bv_w = static_cast<uint32_t>(ctx.r5.u64 >> 32);
  const uint32_t bv_h = static_cast<uint32_t>(ctx.r5.u64 & 0xFFFFFFFFu);
  if (bv_x <= 4096u && bv_y <= 4096u && bv_w >= 1u && bv_w <= 4096u && bv_h >= 1u &&
      bv_h <= 4096u) {
    x = static_cast<float>(bv_x);
    y = static_cast<float>(bv_y);
    w = static_cast<float>(bv_w);
    h = static_cast<float>(bv_h);
    UnpackU64ToTwoF32(ctx.r6.u64, min_z, max_z);
  } else {
    const uint32_t vp_va = ctx.r4.u32;
    if (SafeHostPtr(base, vp_va, 24u) == nullptr) return;
    x = static_cast<float>(LoadBe32(base, vp_va + 0u));
    y = static_cast<float>(LoadBe32(base, vp_va + 4u));
    w = static_cast<float>(LoadBe32(base, vp_va + 8u));
    h = static_cast<float>(LoadBe32(base, vp_va + 12u));
    min_z = LoadBeF32(base, vp_va + 16u);
    max_z = LoadBeF32(base, vp_va + 20u);
  }

  // When FM3 binds the 512x288 DigitalGauge viewport immediately after BeginRender on the
  // Render thread before the first draw, promote this pass to passMode==1 offscreen RTT.
  auto& bridge = Ui4PassiveBridge::Instance();
  if (g_active_pass.pass_mode == kFm3Ui4PassModeMain &&
      x == 0.0f && y == 0.0f &&
      w == static_cast<float>(kFm3Ui4DigitalGaugeWidth) &&
      h == static_cast<float>(kFm3Ui4DigitalGaugeHeight)) {
    const uint64_t gauge_rt = ResolveDigitalGaugeRtHandle(base);
    if (gauge_rt != 0u &&
        bridge.recorder().PromoteActivePassToDigitalGaugeRtt(
            gauge_rt, kFm3Ui4DigitalGaugeWidth, kFm3Ui4DigitalGaugeHeight, 0x00000000u,
            SHIFT_UI4_CLEAR_COLOR, "DigitalGaugeTexture")) {
      bridge.textures().RegisterRtt(gauge_rt, SHIFT_UI4_TEX_RTT_PRESENTATION,
                                    "DigitalGaugeTexture", /*is_srgb=*/kFm3Ui4Gamma2Encode,
                                    kFm3Ui4DigitalGaugeWidth, kFm3Ui4DigitalGaugeHeight);
      g_active_pass = {kFm3Ui4PassModeDigitalGaugeRtt, gauge_rt, kFm3Ui4DigitalGaugeWidth,
                       kFm3Ui4DigitalGaugeHeight};
    }
  }

  bridge.recorder().SetViewport(/*is_cmd=*/false, x, y, w, h, min_z, max_z);
}

// ============================================================================
// COverlayRenderer (FM3 UC VT=0x820F58C4, 16B POS3+D3DCOLOR decl)
// ============================================================================

void ReadOverlayState(uint8_t* base, uint32_t self_va, float play_dx_ndc, float play_dy_ndc,
                      float out_gl_mat[16], ShiftUi4RenderState& out_rs) {
  float vp_x = 0.0f;
  float vp_y = 0.0f;
  float vp_w = 1280.0f;
  float vp_h = 720.0f;
  float min_z = 0.0f;
  float max_z = 1.0f;
  if (SafeHostPtr(base, self_va + kOverlayViewportOffset, 24u) != nullptr) {
    vp_x = static_cast<float>(LoadBe32(base, self_va + kOverlayViewportOffset + 0u));
    vp_y = static_cast<float>(LoadBe32(base, self_va + kOverlayViewportOffset + 4u));
    const uint32_t raw_w = LoadBe32(base, self_va + kOverlayViewportOffset + 8u);
    const uint32_t raw_h = LoadBe32(base, self_va + kOverlayViewportOffset + 12u);
    if (raw_w > 0u && raw_w <= 8192u) vp_w = static_cast<float>(raw_w);
    if (raw_h > 0u && raw_h <= 8192u) vp_h = static_cast<float>(raw_h);
    min_z = LoadBeF32(base, self_va + kOverlayViewportOffset + 16u);
    max_z = LoadBeF32(base, self_va + kOverlayViewportOffset + 20u);
  }
  const bool use_z = LoadU8(base, self_va + kOverlayUseZOffset) != 0u;
  float guest_mat[16]{};
  const bool has_mat =
      DecodeBigEndianMat44(SafeHostPtr(base, self_va + kOverlayTransformOffset, 64u), 64u,
                           guest_mat);
  BuildFm3OverlayGlTransform(has_mat ? guest_mat : nullptr, vp_w, vp_h, play_dx_ndc, play_dy_ndc,
                             out_gl_mat);
  out_rs = MakeFm3OverlayRenderState(vp_x, vp_y, vp_w, vp_h, min_z, max_z, use_z);
}

void EmitCapturedOverlayDraws(uint32_t self_va, uint8_t* base,
                              const std::vector<CapturedOverlayBeginVertices>& captures) {
  if (captures.empty()) return;
  float gl_mat[16]{};
  ShiftUi4RenderState rs{};
  ReadOverlayState(base, self_va, 0.0f, 0.0f, gl_mat, rs);
  for (const auto& cap : captures) {
    if (cap.vbuf_va == 0u || cap.vertex_count == 0u || cap.vertex_count > kMaxOverlayCaptureVerts ||
        cap.stride != kFm3Ui4OverlayVertexStride) {
      continue;
    }
    const uint32_t raw_bytes = cap.vertex_count * cap.stride;
    const uint8_t* src = SafeHostPtr(base, cap.vbuf_va, raw_bytes);
    if (src == nullptr) continue;
    RecordedOverlayDraw d{};
    if (!DecodeFm3OverlayVerticesBeToLe(src, raw_bytes, cap.d3d_prim_type, cap.vertex_count,
                                        cap.stride, d.vertex_bytes, d.vertex_count, d.prim_type)) {
      continue;
    }
    d.vertex_stride = kFm3Ui4OverlayVertexStride;
    std::memcpy(d.transform, gl_mat, sizeof(d.transform));
    d.global_alpha = 1.0f;
    d.rs = rs;
    Ui4PassiveBridge::Instance().recorder().OverlayDraw(d);
  }
}

void ObserveOverlayRecordBegin(PPCContext& ctx, uint8_t* /*base*/) {
  Ui4PassiveBridge::Instance().recorder().OverlayRecordBegin(ctx.r4.u32);
}

void ObserveOverlayRecordEnd(PPCContext& /*ctx*/, uint8_t* /*base*/) {
  Ui4PassiveBridge::Instance().recorder().OverlayRecordEnd(0u);
}

void HandleOverlayPlayCmdBuf(PPCContext& ctx, uint8_t* base,
                             void (*imp_fn)(PPCContext&, uint8_t*)) {
  auto& bridge = Ui4PassiveBridge::Instance();
  if (!bridge.IsCaptureEnabled()) {
    imp_fn(ctx, base);
    return;
  }
  const uint32_t self_va = ctx.r3.u32;
  const uint32_t cmdbuf_id = ctx.r4.u32;
  const float dx_ndc = static_cast<float>(ctx.f1.f64);
  const float dy_ndc = static_cast<float>(ctx.f2.f64);
  if (bridge.IsNativeElideEnabled()) {
    float gl_mat[16]{};
    ShiftUi4RenderState rs{};
    ReadOverlayState(base, self_va, dx_ndc, dy_ndc, gl_mat, rs);
    bridge.recorder().OverlayPlayCommandBuffer(cmdbuf_id, gl_mat, &rs);
    bridge.RecordXenosDrawElided();
    return;
  }
  // Passive / compare=5 oracle: let retail PlayCommandBuffer refresh self+192 via sub_827AB038
  // and execute on Xenos, then replay recorded draws with the exact same M_final_gl + rs.
  imp_fn(ctx, base);
  float gl_mat[16]{};
  ShiftUi4RenderState rs{};
  ReadOverlayState(base, self_va, dx_ndc, dy_ndc, gl_mat, rs);
  bridge.recorder().OverlayPlayCommandBuffer(cmdbuf_id, gl_mat, &rs);
  bridge.RecordXenosDrawSubmitted();
}

void HandleOverlayDraw(PPCContext& ctx, uint8_t* base, void (*imp_fn)(PPCContext&, uint8_t*)) {
  auto& bridge = Ui4PassiveBridge::Instance();
  if (!bridge.IsCaptureEnabled() || g_overlay_scope.active) {
    imp_fn(ctx, base);
    return;
  }
  const uint32_t self_va = ctx.r3.u32;
  const bool elide = bridge.IsNativeElideEnabled();
  g_overlay_scope.active = true;
  g_overlay_scope.elide = elide;
  g_overlay_scope.scratch_cursor = 0u;
  g_overlay_scope.captures.clear();

  // Execute exact retail FM3 PPC tessellation; sub_82A0EB40 captures the 16B BE vertex buffer
  // (redirected to guest scratch when elide==true so Xenos submits zero draw packets).
  imp_fn(ctx, base);

  std::vector<CapturedOverlayBeginVertices> captures = std::move(g_overlay_scope.captures);
  g_overlay_scope.active = false;
  g_overlay_scope.elide = false;
  g_overlay_scope.scratch_cursor = 0u;

  EmitCapturedOverlayDraws(self_va, base, captures);
  if (elide) {
    bridge.RecordXenosDrawElided();
  } else {
    bridge.RecordXenosDrawSubmitted();
  }
}

void HandleBeginVertices(PPCContext& ctx, uint8_t* base, void (*imp_fn)(PPCContext&, uint8_t*)) {
  if (!g_overlay_scope.active) {
    imp_fn(ctx, base);
    return;
  }
  const uint32_t dev_va = ctx.r3.u32;
  const uint32_t d3d_prim = ctx.r4.u32;
  const uint32_t vtx_count = ctx.r5.u32;
  const uint32_t stride = ctx.r6.u32;
  if (!g_overlay_scope.elide) {
    imp_fn(ctx, base);
    const uint32_t vbuf_va = ctx.r3.u32;
    if (vbuf_va != 0u && vtx_count > 0u && stride == kFm3Ui4OverlayVertexStride) {
      g_overlay_scope.captures.push_back({vbuf_va, d3d_prim, vtx_count, stride});
    }
    return;
  }
  // Elided path: keep EndVertices (sub_82A0EB30: *(dev+48) = *(dev+13444)) a 100% safe no-op
  // on the Xenos ring buffer while returning a 16B-aligned guest scratch buffer for CPU tessellation.
  uint8_t* ring_cur = SafeHostPtrWritable(base, dev_va + kD3dDevRingPtrOffset, 4u);
  uint8_t* ring_pending = SafeHostPtrWritable(base, dev_va + kD3dDevPendingRingPtrOffset, 4u);
  if (ring_cur != nullptr && ring_pending != nullptr) {
    std::memcpy(ring_pending, ring_cur, 4u);
  }
  if (vtx_count == 0u || vtx_count > kMaxOverlayCaptureVerts ||
      stride != kFm3Ui4OverlayVertexStride) {
    ctx.r3.u64 = 0u;
    return;
  }
  const uint32_t need_bytes = vtx_count * stride;
  const uint32_t cursor = (g_overlay_scope.scratch_cursor + 15u) & ~15u;
  const uint32_t scratch_base = EnsureOverlayScratchVa(cursor + need_bytes);
  if (scratch_base == 0u) {
    ctx.r3.u64 = 0u;
    return;
  }
  const uint32_t vbuf_va = scratch_base + cursor;
  g_overlay_scope.scratch_cursor = cursor + need_bytes;
  g_overlay_scope.captures.push_back({vbuf_va, d3d_prim, vtx_count, stride});
  ctx.r3.u64 = vbuf_va;
}

// ============================================================================
// CUI4PresentationRenderer::RenderViewToTexture (0x823225D8)
// ============================================================================

void ObservePresentationRenderRtt(PPCContext& ctx, uint8_t* /*base*/) {
  const float rect[4] = {0.0f, 0.0f, 1280.0f, 720.0f};
  Ui4PassiveBridge::Instance().recorder().RecordCustomPresentation(ctx.r3.u32, rect);
}

}  // namespace
}  // namespace cobalt::guest_native::ui4_passive

#define COBALT_UI4_PASSIVE_PRE(hex, observer_fn)                                            \
  extern "C" REX_FUNC(__imp__sub_##hex);                                                    \
  extern "C" REX_FUNC(sub_##hex) {                                                          \
    if (::cobalt::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance()                 \
            .IsCaptureEnabled()) {                                                          \
      ::cobalt::guest_native::ui4_passive::observer_fn(ctx, base);                          \
    }                                                                                       \
    __imp__sub_##hex(ctx, base);                                                            \
  }

#define COBALT_UI4_PASSIVE_DRAW_ELIDABLE(hex, observer_fn)                                  \
  extern "C" REX_FUNC(__imp__sub_##hex);                                                    \
  extern "C" REX_FUNC(sub_##hex) {                                                          \
    auto& bridge = ::cobalt::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();     \
    if (bridge.IsCaptureEnabled()) {                                                        \
      ::cobalt::guest_native::ui4_passive::observer_fn(ctx, base);                          \
      if (bridge.IsNativeElideEnabled()) {                                                  \
        bridge.RecordXenosDrawElided();                                                     \
        return;                                                                             \
      }                                                                                     \
      bridge.RecordXenosDrawSubmitted();                                                    \
    }                                                                                       \
    __imp__sub_##hex(ctx, base);                                                            \
  }

#define COBALT_UI4_PASSIVE_POST(hex, observer_fn)                                           \
  extern "C" REX_FUNC(__imp__sub_##hex);                                                    \
  extern "C" REX_FUNC(sub_##hex) {                                                          \
    const bool capture =                                                                    \
        ::cobalt::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance()                 \
            .IsCaptureEnabled();                                                            \
    const uint32_t self_va = ctx.r3.u32;                                                    \
    __imp__sub_##hex(ctx, base);                                                            \
    if (capture) {                                                                          \
      ::cobalt::guest_native::ui4_passive::observer_fn(self_va, base);                      \
    }                                                                                       \
  }

#define COBALT_UI4_PASSIVE_WRAP(hex, pre_fn, post_fn)                                       \
  extern "C" REX_FUNC(__imp__sub_##hex);                                                    \
  extern "C" REX_FUNC(sub_##hex) {                                                          \
    const bool capture =                                                                    \
        ::cobalt::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance()                 \
            .IsCaptureEnabled();                                                            \
    const uint32_t self_va = ctx.r3.u32;                                                    \
    if (capture) {                                                                          \
      ::cobalt::guest_native::ui4_passive::pre_fn(ctx, base);                               \
    }                                                                                       \
    __imp__sub_##hex(ctx, base);                                                            \
    if (capture) {                                                                          \
      ::cobalt::guest_native::ui4_passive::post_fn(self_va, base);                          \
    }                                                                                       \
  }

// ---- CUserInterface4::Render(passMode) (passMode==1 -> 512x288 DigitalGaugeTexture RTT) ----
COBALT_UI4_PASSIVE_WRAP(82701FA0, ObserveUi4RenderPre, ObserveUi4RenderPost)

// ---- CFixedFunctionRendererX360 46-slot single-bank (VT=0x82002A04) ----
COBALT_UI4_PASSIVE_PRE(827ADE88, ObserveClearZBuffer)
COBALT_UI4_PASSIVE_PRE(827AE110, ObserveBeginRender)
COBALT_UI4_PASSIVE_PRE(827AEBE0, ObserveEndRender)
COBALT_UI4_PASSIVE_PRE(827ADF08, ObserveSetRenderState)
COBALT_UI4_PASSIVE_PRE(827ADF38, ObserveSetSamplerState)
COBALT_UI4_PASSIVE_PRE(827ADF68, ObserveSetStreamSource)
COBALT_UI4_PASSIVE_PRE(827ADF98, ObserveSetIndices)
COBALT_UI4_PASSIVE_DRAW_ELIDABLE(827AF638, ObserveDrawIndexedPrimitive)
COBALT_UI4_PASSIVE_DRAW_ELIDABLE(827AF680, ObserveDrawPrimitive)
COBALT_UI4_PASSIVE_DRAW_ELIDABLE(827AF6C0, ObserveDrawMesh)
COBALT_UI4_PASSIVE_PRE(827AEC88, ObserveResetLights)
COBALT_UI4_PASSIVE_POST(827AFBC8, ObserveAddLightPost)
COBALT_UI4_PASSIVE_PRE(827AF950, ObserveSetMaterial)
COBALT_UI4_PASSIVE_PRE(827AECE0, ObserveSetTexture)
COBALT_UI4_PASSIVE_PRE(827AEE98, ObserveClearTexture)
COBALT_UI4_PASSIVE_PRE(827ADB18, ObserveClearTextures)
COBALT_UI4_PASSIVE_PRE(827AEF60, ObserveSetTextureColorOp)
COBALT_UI4_PASSIVE_PRE(827AF108, ObserveSetTextureAlphaOp)
COBALT_UI4_PASSIVE_PRE(827AF278, ObserveSetTextureSaturation)
COBALT_UI4_PASSIVE_PRE(827AF2F0, ObserveSetTextureTransform)
COBALT_UI4_PASSIVE_DRAW_ELIDABLE(827AE880, ObserveDrawText)
COBALT_UI4_PASSIVE_POST(827ADB70, ObserveSetWorldPost)
COBALT_UI4_PASSIVE_POST(827ADBD8, ObserveSetViewPost)
COBALT_UI4_PASSIVE_POST(827ADC40, ObserveSetProjPost)
COBALT_UI4_PASSIVE_PRE(827AE010, ObserveSetViewport)

// ---- COverlayRenderer (VT=0x820F58C4, 16B POS3+D3DCOLOR stride) ----
#define COBALT_UI4_OVERLAY_DRAW(hex)                                                        \
  extern "C" REX_FUNC(__imp__sub_##hex);                                                    \
  extern "C" REX_FUNC(sub_##hex) {                                                          \
    ::cobalt::guest_native::ui4_passive::HandleOverlayDraw(ctx, base, __imp__sub_##hex);    \
  }

COBALT_UI4_PASSIVE_PRE(827ACBD8, ObserveOverlayRecordBegin)  // [20] COverlayRenderer::RecordBegin
COBALT_UI4_PASSIVE_PRE(827AC5D0, ObserveOverlayRecordEnd)    // [21] COverlayRenderer::RecordEnd
extern "C" REX_FUNC(__imp__sub_827ACD20);
extern "C" REX_FUNC(sub_827ACD20) {                          // [22] COverlayRenderer::PlayCommandBuffer
  ::cobalt::guest_native::ui4_passive::HandleOverlayPlayCmdBuf(ctx, base, __imp__sub_827ACD20);
}
COBALT_UI4_OVERLAY_DRAW(827AC2A0)                            // [13] COverlayRenderer::RenderLine
COBALT_UI4_OVERLAY_DRAW(827AC898)                            // [14] COverlayRenderer::RenderQuad
COBALT_UI4_OVERLAY_DRAW(827AC480)                            // [15] COverlayRenderer::RenderCircle
COBALT_UI4_OVERLAY_DRAW(827AB7F8)                            // [16] COverlayRenderer::RenderRoundedLine
COBALT_UI4_OVERLAY_DRAW(827ACFF0)                            // [17] COverlayRenderer::RenderLineStrip

// D3DDevice_BeginVertices (already in host_overridden_functions): captures/elides ONLY inside
// active COverlayRenderer draw scopes; zero overhead for all other callers.
extern "C" REX_FUNC(__imp__sub_82A0EB40);
extern "C" REX_FUNC(sub_82A0EB40) {
  ::cobalt::guest_native::ui4_passive::HandleBeginVertices(ctx, base, __imp__sub_82A0EB40);
}
#undef COBALT_UI4_OVERLAY_DRAW

// ---- CUI4PresentationRenderer::RenderViewToTexture ----
COBALT_UI4_PASSIVE_PRE(823225D8, ObservePresentationRenderRtt)
