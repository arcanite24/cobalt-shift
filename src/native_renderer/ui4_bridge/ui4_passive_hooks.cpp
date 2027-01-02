#include "native_renderer/ui4_bridge/ui4_passive_hooks.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

#include <rex/cvar.h>

REXCVAR_DEFINE_BOOL(
    cobalt_ui4_passive_capture, false, "Diagnostics",
    "Opt-in Wave P2-5 passive capture of FM3 CFixedFunctionRendererX360 + COverlayRenderer "
    "UI4 command streams (100% disabled by default)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(
    cobalt_ui4_native_elide, false, "Diagnostics",
    "Opt-in Wave P2-5 Xenos UI4 D3D9 draw elision after recording into native "
    "ShiftFixedFuncUiExecutor (default: false to preserve compare=5 Xenos oracle)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_STRING(
    cobalt_ui4_dump_dir, "", "Diagnostics",
    "Optional output directory for passive FM3 UI4 command-stream JSON/binary dumps "
    "(frame_XXXX/xenos_ui4_stream.json + ui4_stream.bin + ui4_frames.jsonl)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace cobalt::native_renderer::ui4_bridge {

namespace {

inline uint16_t ReadBe16(const uint8_t* p) noexcept {
  return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

inline uint32_t ReadBe32(const uint8_t* p) noexcept {
  return (static_cast<uint32_t>(p[0]) << 24) |
         (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) |
         static_cast<uint32_t>(p[3]);
}

inline float ReadBeF32(const uint8_t* p) noexcept {
  const uint32_t bits = ReadBe32(p);
  float val = 0.0f;
  std::memcpy(&val, &bits, sizeof(val));
  return val;
}

std::string Utf16BeToUtf8(const uint16_t* units, size_t count) {
  std::string out;
  out.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    const auto* raw = reinterpret_cast<const uint8_t*>(&units[i]);
    const uint16_t cp = ReadBe16(raw);
    if (cp == 0) break;
    if (cp < 0x80u) {
      out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
      out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
      out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
      out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
      out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
      out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
  }
  return out;
}

}  // namespace

bool DecodeBigEndianMat44(const uint8_t* guest_bytes, size_t available_bytes,
                          float out_mat[16]) noexcept {
  if (guest_bytes == nullptr || available_bytes < 64u || out_mat == nullptr) return false;
  for (int i = 0; i < 16; ++i) {
    out_mat[i] = ReadBeF32(guest_bytes + i * 4);
  }
  return true;
}

bool DecodeBigEndianLight9(const uint8_t* guest_bytes, size_t available_bytes,
                           DecodedGuestLight9& out) noexcept {
  if (guest_bytes == nullptr || available_bytes < 104u) return false;
  out.light_type = ReadBe32(guest_bytes + 0);
  for (int i = 0; i < 4; ++i) out.diffuse[i] = ReadBeF32(guest_bytes + 4 + i * 4);
  for (int i = 0; i < 4; ++i) out.specular[i] = ReadBeF32(guest_bytes + 20 + i * 4);
  for (int i = 0; i < 4; ++i) out.ambient[i] = ReadBeF32(guest_bytes + 36 + i * 4);
  for (int i = 0; i < 3; ++i) out.pos[i] = ReadBeF32(guest_bytes + 52 + i * 4);
  for (int i = 0; i < 3; ++i) out.dir[i] = ReadBeF32(guest_bytes + 64 + i * 4);
  out.falloff = ReadBeF32(guest_bytes + 80);
  for (int i = 0; i < 3; ++i) out.atten[i] = ReadBeF32(guest_bytes + 84 + i * 4);
  out.theta = ReadBeF32(guest_bytes + 96);
  out.phi = ReadBeF32(guest_bytes + 100);
  return true;
}

bool DecodeFm3BigEndianTextRenderInfo(const uint8_t* guest_bytes, size_t available_bytes,
                                      const char* resolved_font_name,
                                      const uint16_t* resolved_utf16be_text,
                                      size_t utf16_code_units,
                                      RecordedTextDraw& out) noexcept {
  if (guest_bytes == nullptr || available_bytes < 120u) return false;

  if (resolved_font_name != nullptr) {
    out.font_name = resolved_font_name;
  } else {
    // FM3 TextRenderInfo +4 = MSVC std::string (SSO buf at +4..+19, len at +20, cap at +24).
    const uint32_t len = ReadBe32(guest_bytes + 20);
    const uint32_t cap = ReadBe32(guest_bytes + 24);
    if (cap < 16u && len < 16u) {
      out.font_name.assign(reinterpret_cast<const char*>(guest_bytes + 4), len);
    } else {
      out.font_name.clear();
    }
  }

  out.text_utf16le.clear();
  if (resolved_utf16be_text != nullptr && utf16_code_units > 0) {
    out.text_utf8 = Utf16BeToUtf8(resolved_utf16be_text, utf16_code_units);
    out.text_utf16le.reserve(utf16_code_units);
    for (size_t i = 0; i < utf16_code_units; ++i) {
      const auto* raw = reinterpret_cast<const uint8_t*>(&resolved_utf16be_text[i]);
      const uint16_t cp = ReadBe16(raw);
      if (cp == 0) break;
      out.text_utf16le.push_back(cp);
    }
  } else {
    // FM3 TextRenderInfo +28 = 28B MSVC std::wstring:
    //   +28 4B alloc/header, +32..+47 SSO buf (8 x uint16_t), +48 len, +52 cap (sub_827A7D38).
    const uint32_t wlen = ReadBe32(guest_bytes + 48);
    const uint32_t wcap = ReadBe32(guest_bytes + 52);
    if (wcap < 8u && wlen < 8u) {
      out.text_utf8 = Utf16BeToUtf8(reinterpret_cast<const uint16_t*>(guest_bytes + 32), wlen);
      out.text_utf16le.reserve(wlen);
      for (uint32_t i = 0; i < wlen; ++i) {
        const uint16_t cp = ReadBe16(guest_bytes + 32u + i * 2u);
        if (cp == 0) break;
        out.text_utf16le.push_back(cp);
      }
    } else {
      out.text_utf8.clear();
    }
  }

  out.font_style_id = ReadBe32(guest_bytes + 56);
  out.box_width_px = static_cast<int32_t>(ReadBe32(guest_bytes + 60));
  out.box_height_px = static_cast<int32_t>(ReadBe32(guest_bytes + 64));
  out.explicit_w = ReadBeF32(guest_bytes + 68);
  out.explicit_h = ReadBeF32(guest_bytes + 72);
  out.render_style = ReadBe32(guest_bytes + 76);
  out.box_mode = ReadBe32(guest_bytes + 80);
  out.color_argb = ReadBe32(guest_bytes + 84);
  out.effects.wordwrap = guest_bytes[88];
  out.horz_align = ReadBe32(guest_bytes + 92);
  out.vert_align = ReadBe32(guest_bytes + 96);
  out.tracking = ReadBeF32(guest_bytes + 100);
  out.leading = ReadBeF32(guest_bytes + 104);
  // Verified sub_827AE880 & sub_827A7980: +108 is a 32-bit integer pixel size (lwa -> fcfid), NOT f32.
  out.size_px = static_cast<float>(static_cast<int32_t>(ReadBe32(guest_bytes + 108)));
  out.horz_scroll = ReadBeF32(guest_bytes + 112);
  out.vert_scroll = ReadBeF32(guest_bytes + 116);
  return true;
}

bool DecodeFm3BigEndianCMeshHeader(const uint8_t* guest_bytes, size_t available_bytes,
                                   DecodedFm3CMeshHeader& out) noexcept {
  // Verified sub_8270A980: +0 vertex_count, +4 subset_count, +48 D3DVertexBuffer, +80 subsets[].
  if (guest_bytes == nullptr || available_bytes < 84u) return false;
  out.vertex_count = ReadBe32(guest_bytes + 0);
  out.subset_count = ReadBe32(guest_bytes + 4);
  out.subsets_ptr = ReadBe32(guest_bytes + 80);
  return true;
}

bool DecodeBigEndianVbToLe(const uint8_t* src_be, size_t src_bytes, uint32_t stride,
                           uint32_t vertex_count, std::vector<uint8_t>& out_le) noexcept {
  out_le.clear();
  if (src_be == nullptr || vertex_count == 0u) return false;
  if (stride < 32u || (stride & 3u) != 0u) stride = 32u;
  const size_t need = static_cast<size_t>(vertex_count) * stride;
  if (src_bytes < need) return false;
  out_le.resize(static_cast<size_t>(vertex_count) * 32u);
  for (uint32_t v = 0; v < vertex_count; ++v) {
    const uint8_t* sv = src_be + static_cast<size_t>(v) * stride;
    uint8_t* dv = out_le.data() + static_cast<size_t>(v) * 32u;
    for (uint32_t f = 0; f < 8u; ++f) {
      const uint32_t le = ReadBe32(sv + f * 4u);
      std::memcpy(dv + f * 4u, &le, 4u);
    }
  }
  return true;
}

bool DecodeBigEndianIbToLe(const uint8_t* src_be, size_t src_bytes, uint32_t index_count,
                           bool index32, std::vector<uint8_t>& out_le,
                           uint32_t& out_max_idx) noexcept {
  out_le.clear();
  out_max_idx = 0u;
  if (src_be == nullptr || index_count == 0u) return false;
  const size_t elem = index32 ? 4u : 2u;
  const size_t need = static_cast<size_t>(index_count) * elem;
  if (src_bytes < need) return false;
  out_le.resize(need);
  if (index32) {
    for (uint32_t i = 0; i < index_count; ++i) {
      const uint32_t le = ReadBe32(src_be + static_cast<size_t>(i) * 4u);
      out_max_idx = std::max(out_max_idx, le);
      std::memcpy(out_le.data() + static_cast<size_t>(i) * 4u, &le, 4u);
    }
  } else {
    for (uint32_t i = 0; i < index_count; ++i) {
      const uint16_t le = ReadBe16(src_be + static_cast<size_t>(i) * 2u);
      out_max_idx = std::max<uint32_t>(out_max_idx, le);
      std::memcpy(out_le.data() + static_cast<size_t>(i) * 2u, &le, 2u);
    }
  }
  return true;
}

bool DecodeFm3OverlayVerticesBeToLe(const uint8_t* src_be, size_t src_bytes,
                                    uint32_t d3d_prim_type, uint32_t vertex_count,
                                    uint32_t stride, std::vector<uint8_t>& out_le,
                                    uint32_t& out_vertex_count,
                                    std::string& out_prim_name) noexcept {
  out_le.clear();
  out_vertex_count = 0u;
  out_prim_name.clear();
  if (src_be == nullptr || vertex_count == 0u || stride != kFm3Ui4OverlayVertexStride) {
    return false;
  }
  const size_t need = static_cast<size_t>(vertex_count) * kFm3Ui4OverlayVertexStride;
  if (src_bytes < need) return false;

  struct OverlayVtxLe {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    uint32_t argb = 0xFFFFFFFFu;
  };
  static_assert(sizeof(OverlayVtxLe) == kFm3Ui4OverlayVertexStride);

  std::vector<OverlayVtxLe> decoded(vertex_count);
  for (uint32_t i = 0; i < vertex_count; ++i) {
    const uint8_t* sp = src_be + static_cast<size_t>(i) * kFm3Ui4OverlayVertexStride;
    decoded[i].x = ReadBeF32(sp + 0u);
    decoded[i].y = ReadBeF32(sp + 4u);
    decoded[i].z = ReadBeF32(sp + 8u);
    decoded[i].argb = ReadBe32(sp + 12u);
  }

  auto same_pos = [](const OverlayVtxLe& a, const OverlayVtxLe& b) noexcept {
    return a.x == b.x && a.y == b.y && a.z == b.z;
  };
  auto push_vtx = [&](const OverlayVtxLe& v) {
    const size_t off = out_le.size();
    out_le.resize(off + sizeof(OverlayVtxLe));
    std::memcpy(out_le.data() + off, &v, sizeof(OverlayVtxLe));
  };

  if (d3d_prim_type == 5u) {  // X360 D3DPT_TRIANGLEFAN (RenderLine/RenderQuad/RenderCircle fill)
    if (vertex_count < 3u) return false;
    const uint32_t tri_count = vertex_count - 2u;
    out_le.reserve(static_cast<size_t>(tri_count) * 3u * sizeof(OverlayVtxLe));
    for (uint32_t i = 1u; i + 1u < vertex_count; ++i) {
      const auto& v0 = decoded[0];
      const auto& v1 = decoded[i];
      const auto& v2 = decoded[i + 1u];
      if (same_pos(v0, v1) || same_pos(v1, v2) || same_pos(v0, v2)) continue;
      push_vtx(v0);
      push_vtx(v1);
      push_vtx(v2);
    }
    out_prim_name = "quad";
  } else if (d3d_prim_type == 6u) {  // X360 D3DPT_TRIANGLESTRIP (RenderLineStrip / outlines)
    if (vertex_count < 3u) return false;
    const uint32_t tri_count = vertex_count - 2u;
    out_le.reserve(static_cast<size_t>(tri_count) * 3u * sizeof(OverlayVtxLe));
    for (uint32_t i = 0u; i + 2u < vertex_count; ++i) {
      const auto& a = decoded[(i & 1u) == 0u ? i : (i + 1u)];
      const auto& b = decoded[(i & 1u) == 0u ? (i + 1u) : i];
      const auto& c = decoded[i + 2u];
      // Skip degenerate bridge triangles (e.g. RenderLineStrip border->fill stitch).
      if (same_pos(a, b) || same_pos(b, c) || same_pos(a, c)) continue;
      push_vtx(a);
      push_vtx(b);
      push_vtx(c);
    }
    out_prim_name = "quad";
  } else if (d3d_prim_type == 4u) {  // X360 D3DPT_TRIANGLELIST
    const uint32_t usable = vertex_count - (vertex_count % 3u);
    if (usable < 3u) return false;
    out_le.resize(static_cast<size_t>(usable) * sizeof(OverlayVtxLe));
    std::memcpy(out_le.data(), decoded.data(), out_le.size());
    out_prim_name = "quad";
  } else if (d3d_prim_type == 2u) {  // X360 D3DPT_LINELIST
    const uint32_t usable = vertex_count & ~1u;
    if (usable < 2u) return false;
    out_le.resize(static_cast<size_t>(usable) * sizeof(OverlayVtxLe));
    std::memcpy(out_le.data(), decoded.data(), out_le.size());
    out_prim_name = "line";
  } else if (d3d_prim_type == 3u) {  // X360 D3DPT_LINESTRIP
    if (vertex_count < 2u) return false;
    out_le.resize(static_cast<size_t>(vertex_count) * sizeof(OverlayVtxLe));
    std::memcpy(out_le.data(), decoded.data(), out_le.size());
    out_prim_name = "line_strip";
  } else {
    return false;
  }

  out_vertex_count = static_cast<uint32_t>(out_le.size() / sizeof(OverlayVtxLe));
  return out_vertex_count > 0u;
}

void BuildFm3OverlayGlTransform(const float* guest_mat_192_le, float vp_w, float vp_h,
                                float play_offset_x_ndc, float play_offset_y_ndc,
                                float out_gl_mat[16]) noexcept {
  if (out_gl_mat == nullptr) return;
  const float safe_w = (vp_w > 0.5f) ? vp_w : 1280.0f;
  const float safe_h = (vp_h > 0.5f) ? vp_h : 720.0f;

  // COverlayRenderer +192 holds M_c in row-major HLSL constant layout (sub_827AB038):
  //   row0 = [ 2/w,  0,    0, -1 ]
  //   row1 = [ 0,   -2/h,  0, +1 ]
  //   row2 = [ 0,    0,    1,  0 ]
  //   row3 = [ 0,    0,    0,  1 ]
  float mc[16]{};
  const bool has_guest_mat =
      guest_mat_192_le != nullptr &&
      (guest_mat_192_le[0] != 0.0f || guest_mat_192_le[1] != 0.0f ||
       guest_mat_192_le[4] != 0.0f || guest_mat_192_le[5] != 0.0f);
  if (has_guest_mat) {
    std::memcpy(mc, guest_mat_192_le, sizeof(mc));
  } else {
    mc[0] = 2.0f / safe_w;
    mc[3] = -1.0f;
    mc[5] = -2.0f / safe_h;
    mc[7] = 1.0f;
    mc[10] = 1.0f;
    mc[15] = 1.0f;
  }

  // Verified sub_827ACD20 (PlayCommandBuffer): converts NDC (dx, dy) to pixel shift
  //   dx_px =  0.5 * (w - 1) * dx_ndc
  //   dy_px = -0.5 * (h - 1) * dy_ndc
  // and post-multiplies M_final_c = M_c * T_c(dx_px, dy_px).
  float final_c[16]{};
  if (play_offset_x_ndc != 0.0f || play_offset_y_ndc != 0.0f) {
    const float dx_px = 0.5f * (safe_w - 1.0f) * play_offset_x_ndc;
    const float dy_px = -0.5f * (safe_h - 1.0f) * play_offset_y_ndc;
    float tc[16]{
        1.0f, 0.0f, 0.0f, dx_px,
        0.0f, 1.0f, 0.0f, dy_px,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    for (int r = 0; r < 4; ++r) {
      for (int c = 0; c < 4; ++c) {
        float acc = 0.0f;
        for (int k = 0; k < 4; ++k) acc += mc[r * 4 + k] * tc[k * 4 + c];
        final_c[r * 4 + c] = acc;
      }
    }
  } else {
    std::memcpy(final_c, mc, sizeof(final_c));
  }

  // Transpose row-major M_final_c into GLSL column-major u.transform for ui4_overlay.vert.
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      out_gl_mat[c * 4 + r] = final_c[r * 4 + c];
    }
  }
}

ShiftUi4RenderState MakeFm3OverlayRenderState(float vp_x, float vp_y, float vp_w, float vp_h,
                                              float min_z, float max_z,
                                              bool use_z_buffer) noexcept {
  ShiftUi4RenderState rs{};
  rs.alpha_blend_enable = 1u;
  rs.src_blend = 6u;  // X360 D3DBLEND_SRCALPHA
  rs.dst_blend = 7u;  // X360 D3DBLEND_INVSRCALPHA
  rs.blend_op = 1u;   // D3DBLENDOP_ADD
  rs.cull_mode = 1u;  // D3DCULL_NONE (2D overlay strips & fans)
  rs.z_enable = use_z_buffer ? 1u : 0u;
  rs.z_write_enable = use_z_buffer ? 1u : 0u;
  rs.z_func = 5u;  // D3DCMP_GREATER (sub_827AC670 sets 44=4 Xenos kGreater; grid.fh1dump #1860..#1871)
  rs.alpha_test_enable = 0u;
  rs.viewport[0] = vp_x;
  rs.viewport[1] = vp_y;
  rs.viewport[2] = (vp_w > 0.5f) ? vp_w : 1280.0f;
  rs.viewport[3] = (vp_h > 0.5f) ? vp_h : 720.0f;
  rs.viewport[4] = min_z;
  rs.viewport[5] = max_z;
  return rs;
}

bool DecodeXenosTexFetchDimensions(uint32_t fetch_w2, uint16_t& out_width,
                                   uint16_t& out_height) noexcept {
  const uint32_t w = (fetch_w2 & 0x1FFFu) + 1u;
  const uint32_t h = ((fetch_w2 >> 13) & 0x1FFFu) + 1u;
  if (w == 0u || h == 0u || w > 8192u || h > 8192u) return false;
  out_width = static_cast<uint16_t>(w);
  out_height = static_cast<uint16_t>(h);
  return true;
}

bool DecodeX360SurfaceSizeWord(uint32_t size_word, uint32_t& out_width,
                               uint32_t& out_height) noexcept {
  // Verified FM3 UC sub_824B3E00 (IDirect3DSurface9 + 36):
  //   rlwinm r11, r10, 14, 18, 31 -> ((size_word >> 18) & 0x3FFF) + 1 = width
  //   rlwinm r10, r10, 29, 17, 31 -> ((size_word >> 3) & 0x7FFF) + 1 = height
  const uint32_t w = ((size_word >> 18u) & 0x3FFFu) + 1u;
  const uint32_t h = ((size_word >> 3u) & 0x7FFFu) + 1u;
  if (w == 0u || h == 0u || w > 8192u || h > 8192u) return false;
  out_width = w;
  out_height = h;
  return true;
}

bool DecodeFm3BigEndianTextureResource(const uint8_t* guest_bytes, size_t available_bytes,
                                       const char* resolved_path,
                                       uint16_t width, uint16_t height,
                                       DecodedFm3TextureResource& out) noexcept {
  // FM3 UC CTextureResource verified layout (sub_82249590, sub_827859B8, sub_82785810):
  //   +36 u32 state_a == 4 && +40 u32 state_b == 4 => ready
  //   +100 u32 tex_type (1=2D, 2=cube/vol), +104 u32 source_kind (1=file-backed)
  //   +108 28B MSVC std::string VFS path (+112 SSO/ptr, +128 len, +132 cap)
  //   +184 u32 CTexture* (whose +4 is IDirect3DTexture9*)
  if (guest_bytes == nullptr || available_bytes < 188u) return false;
  out.state_a = ReadBe32(guest_bytes + 36);
  out.state_b = ReadBe32(guest_bytes + 40);
  out.ready = (out.state_a == 4u && out.state_b == 4u);
  out.tex_type = ReadBe32(guest_bytes + 100);
  out.source_kind = ReadBe32(guest_bytes + 104);
  out.ctexture_ptr = ReadBe32(guest_bytes + 184);
  out.width = width;
  out.height = height;
  out.is_srgb = kFm3Ui4Gamma2Encode;  // false in FM3 UI4
  if (resolved_path != nullptr && resolved_path[0] != '\0') {
    out.path = resolved_path;
  } else if (out.source_kind == 1u) {
    // Inline SSO fallback for short VFS paths stored directly in CTextureResource + 108.
    const uint32_t plen = ReadBe32(guest_bytes + 128);
    const uint32_t pcap = ReadBe32(guest_bytes + 132);
    if (pcap < 16u && plen > 0u && plen < 16u) {
      out.path.assign(reinterpret_cast<const char*>(guest_bytes + 112), plen);
    } else {
      out.path.clear();
    }
  } else {
    out.path.clear();
  }
  return true;
}

Ui4PassiveBridge::Ui4PassiveBridge() : recorder_(&textures_) {}

Ui4PassiveBridge& Ui4PassiveBridge::Instance() {
  static Ui4PassiveBridge instance;
  return instance;
}

bool Ui4PassiveBridge::IsCaptureEnabled() const noexcept {
  return REXCVAR_GET(cobalt_ui4_passive_capture) || REXCVAR_GET(cobalt_ui4_native_elide) ||
         native_elide_test_override_.load(std::memory_order_relaxed);
}

bool Ui4PassiveBridge::IsNativeElideEnabled() const noexcept {
  if (!native_executor_ready_.load(std::memory_order_acquire)) return false;
  return REXCVAR_GET(cobalt_ui4_native_elide) ||
         native_elide_test_override_.load(std::memory_order_relaxed);
}

std::filesystem::path Ui4PassiveBridge::DumpDirectory() const {
  return std::filesystem::path(REXCVAR_GET(cobalt_ui4_dump_dir));
}

void Ui4PassiveBridge::BeginDigitalGaugeRttPass(uint64_t rtt_handle, const std::string& label) {
  if (rtt_handle != 0u) {
    textures_.RegisterRtt(rtt_handle, SHIFT_UI4_TEX_RTT_PRESENTATION, label,
                          /*is_srgb=*/kFm3Ui4Gamma2Encode,
                          kFm3Ui4DigitalGaugeWidth, kFm3Ui4DigitalGaugeHeight);
  }
  recorder_.RecordOffscreenRtt(kFm3Ui4PassModeDigitalGaugeRtt, label, rtt_handle);
  recorder_.BeginRender(/*is_cmd=*/false, kFm3Ui4PassModeDigitalGaugeRtt, 0x00000000u,
                        rtt_handle, kFm3Ui4DigitalGaugeWidth, kFm3Ui4DigitalGaugeHeight,
                        SHIFT_UI4_CLEAR_COLOR);
  recorder_.SetViewport(/*is_cmd=*/false, 0.0f, 0.0f,
                        static_cast<float>(kFm3Ui4DigitalGaugeWidth),
                        static_cast<float>(kFm3Ui4DigitalGaugeHeight), 0.0f, 1.0f);
}

void Ui4PassiveBridge::EndDigitalGaugeRttPass(float restore_w, float restore_h) {
  recorder_.EndRender(/*is_cmd=*/false, 0u);
  // Always restore the main-screen viewport so an offscreen 512x288 DigitalGaugeTexture
  // pass can never leak its smaller viewport into subsequent Main HUD draws.
  recorder_.SetViewport(/*is_cmd=*/false, 0.0f, 0.0f,
                        restore_w > 0.0f ? restore_w : 1280.0f,
                        restore_h > 0.0f ? restore_h : 720.0f, 0.0f, 1.0f);
}

bool Ui4PassiveBridge::FlushFrameDump(uint32_t frame_index, uint8_t projection_mode) {
  if (!IsCaptureEnabled()) return false;
  const auto root = DumpDirectory();
  if (root.empty()) return false;

  char fname[32];
  std::snprintf(fname, sizeof(fname), "frame_%04u", frame_index);
  const auto frame_dir = root / fname;

  const auto stream = recorder_.BuildCommandStream(projection_mode);
  if (!recorder_.WriteFrameDump(frame_dir, "xenos_ui4_stream.json")) return false;
  if (stream.command_bytes != nullptr && stream.command_bytes_size > 0) {
    std::ofstream bf(frame_dir / "ui4_stream.bin", std::ios::binary | std::ios::trunc);
    if (!bf) return false;
    bf.write(reinterpret_cast<const char*>(stream.command_bytes),
             static_cast<std::streamsize>(stream.command_bytes_size));
    if (!bf) return false;
  }
  return recorder_.AppendFrameJsonl(root / "ui4_frames.jsonl");
}

}  // namespace cobalt::native_renderer::ui4_bridge
