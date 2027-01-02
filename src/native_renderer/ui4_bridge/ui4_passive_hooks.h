// Opt-in passive hook & guest-memory decoder bridge for Wave P2-5 FM3 UC Anark UI4
// command-stream capture. Strictly disabled by default (cobalt_ui4_passive_capture=false)
// so FM3 runtime behavior is 100% unchanged until explicitly enabled.
//
// FM3 UC v0.0.0.8 verified architectural traits (#363 §1 & §3):
//   - CFixedFunctionRendererX360 (VT=0x82002A04): 46-slot single-bank (no GPU cmdbuf dual-bank)
//   - gamma2_encode = false (NO sRGB->linear decode and NO sqrt() gamma-2.0 encode)
//   - g_Material = 6 regs (7 for blur), g_Lights = 8 lights x 7 float4s (56 regs)
//   - VS viewport pixel-snap via c0 viewportSize
//   - COverlayRendererDecl (sub_827AC958): 16B stride (POS3 +0, D3DCOLOR +12, no UV!)
//   - CUserInterface4::Render(passMode==1) (sub_82701FA0) routes DigitalGauges (Dash_*.bgf)
//     to the 512x288 A8R8G8B8 DigitalGaugeTexture RTT handle at ui4+124 through the same
//     CFixedFunctionRendererX360 command stream.
#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

#include "native_renderer/ui4_bridge/ui4_command_recorder.h"
#include "native_renderer/ui4_bridge/ui4_texture_registry.h"

namespace cobalt::native_renderer::ui4_bridge {

// Verified FM3 UC v0.0.0.8 UI4 renderer profile constants (#363 §1 & §3).
inline constexpr bool kFm3Ui4SingleBank = true;
inline constexpr bool kFm3Ui4Gamma2Encode = false;
inline constexpr uint32_t kFm3Ui4MaxLights = 8u;
inline constexpr uint32_t kFm3Ui4MaterialRegs = 6u;
inline constexpr uint32_t kFm3Ui4FfVertexStride = 32u;
inline constexpr uint32_t kFm3Ui4OverlayVertexStride = 16u;
inline constexpr uint16_t kFm3Ui4DigitalGaugeWidth = 512u;
inline constexpr uint16_t kFm3Ui4DigitalGaugeHeight = 288u;
inline constexpr uint32_t kFm3Ui4PassModeMain = 0u;
inline constexpr uint32_t kFm3Ui4PassModeDigitalGaugeRtt = 1u;

// Exact FM3 UC CFixedFunctionRendererX360 VS pixel-snapping (#363 §1):
//   floor((clip.xy / clip.w + 1.0) * viewportSize.xy + 0.001) - 0.5
// then rescaled back by viewportSize.wz (= 1 / viewportSize.xy) and multiplied by clip.w.
inline void ApplyFm3ViewportPixelSnap(float clip_x, float clip_y, float clip_w,
                                      float viewport_w, float viewport_h,
                                      float& out_clip_x, float& out_clip_y) noexcept {
  if (clip_w == 0.0f || viewport_w <= 0.0f || viewport_h <= 0.0f) {
    out_clip_x = clip_x;
    out_clip_y = clip_y;
    return;
  }
  const float half_w = viewport_w * 0.5f;
  const float half_h = viewport_h * 0.5f;
  const float sx = std::floor((clip_x / clip_w + 1.0f) * half_w + 0.001f) - 0.5f;
  const float sy = std::floor((clip_y / clip_w + 1.0f) * half_h + 0.001f) - 0.5f;
  out_clip_x = (sx / half_w - 1.0f) * clip_w;
  out_clip_y = (sy / half_h - 1.0f) * clip_w;
}

struct DecodedGuestLight9 {
  uint32_t light_type = 0;  // 1=POINT, 2=SPOT, 3=DIRECTIONAL
  float diffuse[4]{};
  float specular[4]{};
  float ambient[4]{};
  float pos[3]{};
  float dir[3]{};
  float falloff = 1.0f;
  float atten[3]{1.0f, 0.0f, 0.0f};
  float theta = 0.0f;
  float phi = 0.0f;
};

// Decodes a 64-byte big-endian row-major float4x4 matrix.
bool DecodeBigEndianMat44(const uint8_t* guest_bytes, size_t available_bytes,
                          float out_mat[16]) noexcept;

// Decodes a 104-byte big-endian D3DLIGHT9 struct.
bool DecodeBigEndianLight9(const uint8_t* guest_bytes, size_t available_bytes,
                           DecodedGuestLight9& out) noexcept;

// Decodes FM3 UC TextRenderInfo (verified sub_827AE880 / sub_827A7D38 / sub_827A7980):
//   +0  28B MSVC std::string font_name (+4 SSO/ptr, +20 len, +24 cap)
//   +28 28B MSVC std::wstring text     (+32 SSO/ptr, +48 len, +52 cap)
//   +56 u32 font_style_id, +84 BE ARGB, +108 u32/i32 integer size_px (NOT f32).
bool DecodeFm3BigEndianTextRenderInfo(const uint8_t* guest_bytes, size_t available_bytes,
                                      const char* resolved_font_name,
                                      const uint16_t* resolved_utf16be_text,
                                      size_t utf16_code_units,
                                      RecordedTextDraw& out) noexcept;

// Clean-room metadata decoded from FM3 UC CMesh header (verified sub_8270A980):
//   +0 u32 vertex_count, +4 u32 subset_count, +48 embedded D3DVertexBuffer (stride 32),
//   +80 u32 subsets_ptr (36B stride: +0 u32 index_count, +4 embedded D3DIndexBuffer).
struct DecodedFm3CMeshHeader {
  uint32_t vertex_count = 0;
  uint32_t subset_count = 0;
  uint32_t subsets_ptr = 0;
};

bool DecodeFm3BigEndianCMeshHeader(const uint8_t* guest_bytes, size_t available_bytes,
                                   DecodedFm3CMeshHeader& out) noexcept;

// Swaps big-endian Xbox 360 32B UI4 fixed-function vertices (8 x f32) to little-endian.
bool DecodeBigEndianVbToLe(const uint8_t* src_be, size_t src_bytes, uint32_t stride,
                           uint32_t vertex_count, std::vector<uint8_t>& out_le) noexcept;

// Swaps big-endian Xbox 360 16-bit or 32-bit index buffer entries to little-endian.
bool DecodeBigEndianIbToLe(const uint8_t* src_be, size_t src_bytes, uint32_t index_count,
                           bool index32, std::vector<uint8_t>& out_le,
                           uint32_t& out_max_idx) noexcept;

// Decodes big-endian Xbox 360 COverlayRenderer 16B vertices (POS3 float[3] +0, D3DCOLOR +12;
// verified sub_827AC958 / sub_827ACFF0 / sub_827ABAD0 / sub_827ABED8) to little-endian and
// expands X360 D3DPT_TRIANGLEFAN (5) / D3DPT_TRIANGLESTRIP (6) into TRIANGLELIST ("quad")
// for ShiftFixedFuncUiExecutor::exec_draw_overlay (skipping degenerate strip bridge tris).
bool DecodeFm3OverlayVerticesBeToLe(const uint8_t* src_be, size_t src_bytes,
                                    uint32_t d3d_prim_type, uint32_t vertex_count,
                                    uint32_t stride, std::vector<uint8_t>& out_le,
                                    uint32_t& out_vertex_count,
                                    std::string& out_prim_name) noexcept;

// Builds the GLSL column-major 4x4 transform for ui4_overlay.vert from COverlayRenderer+192
// (verified sub_827AB038 transposed ortho/rot matrix) and optional PlayCommandBuffer
// (sub_827ACD20) NDC offset (play_offset_x_ndc, play_offset_y_ndc).
void BuildFm3OverlayGlTransform(const float* guest_mat_192_le, float vp_w, float vp_h,
                                float play_offset_x_ndc, float play_offset_y_ndc,
                                float out_gl_mat[16]) noexcept;

// Builds ShiftUi4RenderState matching COverlayRenderer::BeginRender (sub_827AC670):
// alpha blend SRCALPHA(6)/INVSRCALPHA(7)/ADD(1), cull NONE(1), optional z-buffer (+164).
ShiftUi4RenderState MakeFm3OverlayRenderState(float vp_x, float vp_y, float vp_w, float vp_h,
                                              float min_z, float max_z,
                                              bool use_z_buffer) noexcept;

// Extracts (width, height) from Xbox 360 Xenos IDirect3DTexture9 fetch dword 2 (+36,
// verified sub_824AC6D0): width = (fetch_w2 & 0x1FFF) + 1, height = ((fetch_w2 >> 13) & 0x1FFF) + 1.
bool DecodeXenosTexFetchDimensions(uint32_t fetch_w2, uint16_t& out_width,
                                   uint16_t& out_height) noexcept;

// Clean-room metadata decoded from FM3 UC CTextureResource
// (+36/+40 ready == 4/4, +100 type, +104 source_kind==1 file-backed,
//  +108 28B MSVC std::string VFS path, +184 CTexture* -> +4 IDirect3DTexture9*).
struct DecodedFm3TextureResource {
  bool ready = false;
  uint32_t state_a = 0;
  uint32_t state_b = 0;
  uint32_t tex_type = 0;
  uint32_t source_kind = 0;
  uint32_t ctexture_ptr = 0;
  uint16_t width = 0;
  uint16_t height = 0;
  bool is_srgb = false;  // Always false in FM3 UI4 (gamma2_encode=false)
  std::string path;
};

bool DecodeX360SurfaceSizeWord(uint32_t size_word, uint32_t& out_width,
                               uint32_t& out_height) noexcept;

// Verified FM3 UC sub_827ADE88 (CFixedFunctionRendererX360::ClearZBuffer):
// calls IDirect3DDevice9::Clear(z=0.0f) strictly when d3d_dev != 0 && *(u8*)(self+948) == 0.
inline bool ShouldEmitFm3ClearZBuffer(uint32_t d3d_dev_va, uint8_t skip_after_begin_render) noexcept {
  return d3d_dev_va != 0u && skip_after_begin_render == 0u;
}

// Seeds the verified FM3 CFixedFunctionRendererX360 D3DXEffect technique pass defaults
// (sub_827AE110 caches +952/+956/+960; sub_827AFB10 restores WVP/viewport/lights without D3DRS_*).
// Every value below is verified from live retail Xenos grid.fh1dump #1872..#1939:
//   Z=on/wr(greater), alphaTest=on(greater, 0.0), blend=0x010B0706(op=0), cull=back (CW=2).
inline void SeedFm3FixedFuncPassDefaults(Ui4CommandRecorder& recorder, bool is_cmd) {
  recorder.SetRenderState(is_cmd, 40u, 1u);   // D3DRS_ZENABLE = TRUE
  recorder.SetRenderState(is_cmd, 44u, 4u);   // D3DRS_ZFUNC = Xenos kGreater (4 -> D3D9 5)
  recorder.SetRenderState(is_cmd, 48u, 1u);   // D3DRS_ZWRITEENABLE = TRUE
  recorder.SetRenderState(is_cmd, 56u, 2u);   // D3DRS_CULLMODE = X360 D3DCULL_CW (back)
  recorder.SetRenderState(is_cmd, 60u, 1u);   // D3DRS_ALPHABLENDENABLE = TRUE
  recorder.SetRenderState(is_cmd, 72u, 6u);   // D3DRS_SRCBLEND = X360 D3DBLEND_SRCALPHA
  recorder.SetRenderState(is_cmd, 76u, 7u);   // D3DRS_DESTBLEND = X360 D3DBLEND_INVSRCALPHA
  recorder.SetRenderState(is_cmd, 80u, 0u);   // D3DRS_BLENDOP = Xenos kAdd (0 -> D3D9 1)
  recorder.SetRenderState(is_cmd, 96u, 1u);   // D3DRS_ALPHATESTENABLE = TRUE
  recorder.SetRenderState(is_cmd, 100u, 0u);  // D3DRS_ALPHAREF = 0
  recorder.SetRenderState(is_cmd, 104u, 4u);  // D3DRS_ALPHAFUNC = Xenos kGreater (4 -> D3D9 5)
}

bool DecodeFm3BigEndianTextureResource(const uint8_t* guest_bytes, size_t available_bytes,
                                       const char* resolved_path,
                                       uint16_t width, uint16_t height,
                                       DecodedFm3TextureResource& out) noexcept;

class Ui4PassiveBridge {
 public:
  static Ui4PassiveBridge& Instance();

  bool IsCaptureEnabled() const noexcept;
  bool IsNativeElideEnabled() const noexcept;
  bool IsNativeExecutorReady() const noexcept {
    return native_executor_ready_.load(std::memory_order_acquire);
  }
  void SetNativeExecutorReady(bool ready) noexcept {
    native_executor_ready_.store(ready, std::memory_order_release);
  }
  std::filesystem::path DumpDirectory() const;

  void RecordXenosDrawElided() noexcept {
    xenos_ui4_draws_elided_.fetch_add(1u, std::memory_order_relaxed);
  }
  void RecordXenosDrawSubmitted() noexcept {
    xenos_ui4_draws_submitted_.fetch_add(1u, std::memory_order_relaxed);
  }
  uint64_t xenos_ui4_draws_elided() const noexcept {
    return xenos_ui4_draws_elided_.load(std::memory_order_relaxed);
  }
  uint64_t xenos_ui4_draws_submitted() const noexcept {
    return xenos_ui4_draws_submitted_.load(std::memory_order_relaxed);
  }
  void ResetElideCounters() noexcept {
    xenos_ui4_draws_elided_.store(0u, std::memory_order_relaxed);
    xenos_ui4_draws_submitted_.store(0u, std::memory_order_relaxed);
  }
  // Unit-test override (never set by production code; default cvar remains false).
  void SetNativeElideForTesting(bool enabled) noexcept {
    native_elide_test_override_.store(enabled, std::memory_order_relaxed);
  }

  Ui4TextureRegistry& textures() noexcept { return textures_; }
  Ui4CommandRecorder& recorder() noexcept { return recorder_; }

  // Records a CUserInterface4::Render(passMode==1) (sub_82701FA0) offscreen 512x288
  // DigitalGaugeTexture RTT pass routing through CFixedFunctionRendererX360.
  void BeginDigitalGaugeRttPass(uint64_t rtt_handle, const std::string& label = "DigitalGaugeTexture");
  void EndDigitalGaugeRttPass(float restore_w = 1280.0f, float restore_h = 720.0f);

  // Lock-free cross-thread handoff of the latest DigitalGaugeTexture CTextureResource*
  // registered on the UI thread (sub_82701FA0) for Render-thread consumption (sub_827AE110).
  void SetRegisteredDigitalGaugeRt(uint64_t rtt_handle) noexcept {
    registered_digital_gauge_rt_.store(rtt_handle, std::memory_order_release);
  }
  uint64_t RegisteredDigitalGaugeRt() const noexcept {
    return registered_digital_gauge_rt_.load(std::memory_order_acquire);
  }

  // Called once per frame boundary when passive capture is enabled; writes
  // frame_XXXX/xenos_ui4_stream.json + ui4_stream.bin and appends ui4_frames.jsonl.
  bool FlushFrameDump(uint32_t frame_index, uint8_t projection_mode = 0);

 private:
  Ui4PassiveBridge();
  Ui4TextureRegistry textures_;
  Ui4CommandRecorder recorder_;
  std::atomic<uint64_t> xenos_ui4_draws_elided_{0u};
  std::atomic<uint64_t> xenos_ui4_draws_submitted_{0u};
  std::atomic<uint64_t> registered_digital_gauge_rt_{0u};
  std::atomic<bool> native_executor_ready_{false};
  std::atomic<bool> native_elide_test_override_{false};
};

}  // namespace cobalt::native_renderer::ui4_bridge
