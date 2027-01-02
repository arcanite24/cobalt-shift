#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "native_renderer/forzatech_bridge/ui4_stream_latch.h"
#include "native_renderer/ui4_bridge/ui4_command_recorder.h"
#include "native_renderer/ui4_bridge/ui4_command_stream_abi.h"
#include "native_renderer/ui4_bridge/ui4_passive_hooks.h"
#include "native_renderer/ui4_bridge/ui4_texture_registry.h"

#define CHECK(cond)                                                                           \
  do {                                                                                        \
    if (!(cond)) {                                                                            \
      std::fprintf(stderr, "CHECK FAILED (%s:%d): %s\n", __FILE__, __LINE__, #cond);          \
      std::exit(1);                                                                           \
    }                                                                                         \
  } while (0)

namespace {

using namespace cobalt::native_renderer::ui4_bridge;

void WriteBe16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  p[1] = static_cast<uint8_t>(v & 0xFFu);
}

void WriteBe32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
  p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
  p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  p[3] = static_cast<uint8_t>(v & 0xFFu);
}

void WriteBeF32(uint8_t* p, float v) {
  uint32_t bits = 0;
  std::memcpy(&bits, &v, sizeof(bits));
  WriteBe32(p, bits);
}

void TestFm3WireFormatAndDigitalGaugeRtt() {
  // Verify FM3 UC architectural traits (#363 §1 & §3) and default-OFF capture guard.
  CHECK(kFm3Ui4SingleBank == true);
  CHECK(kFm3Ui4Gamma2Encode == false);
  CHECK(kFm3Ui4MaxLights == 8u);
  CHECK(kFm3Ui4OverlayVertexStride == 16u);
  CHECK(kFm3Ui4DigitalGaugeWidth == 512u);
  CHECK(kFm3Ui4DigitalGaugeHeight == 288u);
  CHECK(Ui4PassiveBridge::Instance().IsCaptureEnabled() == false);

  Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
  rec.ResetFrame(42u, 1280u, 720u);

  constexpr uint64_t kGaugeRtt = 0x41200000ull;
  constexpr uint64_t kDialTex = 0x41201000ull;
  reg.RegisterRtt(kGaugeRtt, SHIFT_UI4_TEX_RTT_PRESENTATION, "DigitalGaugeTexture",
                  /*is_srgb=*/false, kFm3Ui4DigitalGaugeWidth, kFm3Ui4DigitalGaugeHeight);
  reg.RegisterXds(kDialTex, "media/digitalgauges/dash_fiesta/dial.xds",
                  /*is_srgb=*/false, 512u, 288u);

  // FM3 CUserInterface4::Render(passMode == 1) routes DigitalGauges to 512x288 RTT.
  rec.RecordOffscreenRtt(kFm3Ui4PassModeDigitalGaugeRtt, "DigitalGaugeTexture", kGaugeRtt);
  rec.BeginRender(/*is_cmd=*/false, kFm3Ui4PassModeDigitalGaugeRtt, 0x00000000u,
                  kGaugeRtt, kFm3Ui4DigitalGaugeWidth, kFm3Ui4DigitalGaugeHeight,
                  SHIFT_UI4_CLEAR_COLOR);
  rec.SetViewport(/*is_cmd=*/false, 0.0f, 0.0f, 512.0f, 288.0f, 0.0f, 1.0f);

  // FM3 gamma2_encode == false -> SetMaterial bypasses IEC sRGB->linear decode!
  const float amb[4] = {0.5f, 0.5f, 0.5f, 1.0f};
  const float diff[4] = {0.5f, 0.25f, 0.75f, 1.0f};
  const float emis[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  const float spec[4] = {1.0f, 1.0f, 1.0f, 1.0f};
  const float blur[2] = {0.0f, 0.0f};
  rec.SetMaterial(/*is_cmd=*/false, amb, diff, emis, spec, 16.0f, 1.0f, blur, false,
                  /*bypass_srgb_decode=*/!kFm3Ui4Gamma2Encode);

  // FM3 supports up to 8 simultaneous lights in g_Lights (verify multi-light wire packing!).
  const float lpos[3] = {0.0f, 10.0f, -5.0f};
  const float ldir[3] = {0.0f, -1.0f, 0.0f};
  const float latten[3] = {1.0f, 0.0f, 0.0f};
  rec.AddLight(false, 3u, diff, spec, amb, lpos, ldir, 1.0f, latten, 0.0f, 0.0f, true);
  rec.AddLight(false, 1u, diff, spec, amb, lpos, ldir, 1.0f, latten, 0.0f, 0.0f, true);

  rec.SetTexture(/*is_cmd=*/false, 0u, kDialTex, /*resource_ready=*/true);
  rec.SetTextureColorOp(/*is_cmd=*/false, 0u, 4u, 2u, 1u);  // D3DTOP_MODULATE
  rec.SetTextureAlphaOp(/*is_cmd=*/false, 0u, 4u, 2u, 3u);  // arg2==3 override
  rec.SetStreamSource(/*is_cmd=*/false, 0x50000000ull, kFm3Ui4FfVertexStride);
  rec.SetIndices(/*is_cmd=*/false, 0x50001000ull);

  // Supply captured 4x32B vertices + 6x2B indices for canonical wire emission.
  std::vector<uint8_t> vb(4u * 32u, 0u);
  std::vector<uint8_t> ib(6u * 2u, 0u);
  rec.DrawIndexedPrimitiveWithGeometry(/*is_cmd=*/false, 4u, 0u, 0u, 2u,
                                       4u, vb, 6u, false, ib);

  // Emit DrawText with UTF-16LE payload.
  RecordedTextDraw td{};
  td.font_name = "Forza";
  td.text_utf8 = "88";
  td.text_utf16le = {'8', '8'};
  td.size_px = 28.0f;
  td.color_argb = 0xFFFFFFFFu;
  rec.DrawText(/*is_cmd=*/false, td);
  rec.EndRender(/*is_cmd=*/false, kGaugeRtt);

  // Also test COverlayRenderer 16B vertex stride wire record.
  RecordedOverlayDraw ov{};
  ov.prim_type = "quad";
  ov.vertex_count = 4u;
  ov.vertex_stride = kFm3Ui4OverlayVertexStride;
  ov.vertex_bytes.assign(4u * kFm3Ui4OverlayVertexStride, 0u);
  rec.OverlayDraw(ov);

  const auto stream = rec.BuildCommandStream(0u);
  CHECK(stream.abi_version == SHIFT_UI4_COMMAND_STREAM_ABI_VERSION);
  CHECK(stream.frame_index == 42u);
  // Note: host-diagnostic OFFSCREEN_RTT (9) stays JSON-only; wire emits opcodes 1..8!
  CHECK(stream.command_count == 5u);

  std::vector<ShiftUi4CmdOpcode> ops;
  CHECK(Ui4CommandRecorder::ParseBinaryStreamOpcodes(stream, ops));
  CHECK(ops.size() == 5u);
  CHECK(ops[0] == SHIFT_UI4_CMD_BEGIN_PASS);
  CHECK(ops[1] == SHIFT_UI4_CMD_DRAW_FF_MESH);
  CHECK(ops[2] == SHIFT_UI4_CMD_DRAW_TEXT);
  CHECK(ops[3] == SHIFT_UI4_CMD_END_PASS);
  CHECK(ops[4] == SHIFT_UI4_CMD_DRAW_OVERLAY);

  // Decode wire records back directly with canonical ShiftUi4Cmd* structs from forzatech_ui4_stream_wire.h!
  uint32_t off = 0u;
  ShiftUi4CmdBeginPass bp{};
  std::memcpy(&bp, stream.command_bytes + off, sizeof(bp));
  CHECK(bp.hdr.opcode == SHIFT_UI4_CMD_BEGIN_PASS);
  CHECK(bp.rt_target_id == kGaugeRtt);
  CHECK(bp.rt_width == 512u && bp.rt_height == 288u);
  CHECK(bp.clear_flags == SHIFT_UI4_CLEAR_COLOR);
  CHECK(bp.gamma2_encode == 0u);
  CHECK(bp.fm3_pixel_snap == 1u);
  CHECK(bp.pass_mode == 1u);
  off += bp.hdr.total_bytes;

  ShiftUi4CmdDrawFfMesh dm{};
  std::memcpy(&dm, stream.command_bytes + off, sizeof(dm));
  CHECK(dm.hdr.opcode == SHIFT_UI4_CMD_DRAW_FF_MESH);
  CHECK(dm.light_count == 2u);
  CHECK(dm.stage_count == 1u);
  CHECK(dm.vertex_count == 4u && dm.vertex_stride == 32u);
  CHECK(dm.index_count == 6u);
  CHECK((dm.flags & SHIFT_UI4_FF_FLAG_FM3_PIXEL_SNAP) != 0u);
  CHECK((dm.flags & SHIFT_UI4_FF_FLAG_GAMMA2_ENCODE) == 0u);
  CHECK(std::fabs(dm.material.diffuse[0] - 0.5f) < 1e-5f);
  CHECK(std::fabs(dm.material.diffuse[1] - 0.25f) < 1e-5f);
  CHECK(dm.material.is_linear_input == 1u);
  CHECK(dm.rs.src_blend == 6u && dm.rs.dst_blend == 7u && dm.rs.cull_mode == 2u);
  off += dm.hdr.total_bytes;

  ShiftUi4CmdDrawText dt{};
  std::memcpy(&dt, stream.command_bytes + off, sizeof(dt));
  CHECK(dt.hdr.opcode == SHIFT_UI4_CMD_DRAW_TEXT);
  CHECK(dt.font_name_bytes == 5u);
  CHECK(dt.utf16_chars == 2u);
  off += dt.hdr.total_bytes;

  ShiftUi4CmdEndPass ep{};
  std::memcpy(&ep, stream.command_bytes + off, sizeof(ep));
  CHECK(ep.hdr.opcode == SHIFT_UI4_CMD_END_PASS);
  CHECK(ep.rt_target_id == kGaugeRtt);
  off += ep.hdr.total_bytes;

  ShiftUi4CmdDrawOverlay dov{};
  std::memcpy(&dov, stream.command_bytes + off, sizeof(dov));
  CHECK(dov.hdr.opcode == SHIFT_UI4_CMD_DRAW_OVERLAY);
  CHECK(dov.vertex_count == 4u);
  CHECK(dov.vertex_stride == 16u);
  off += dov.hdr.total_bytes;
  CHECK(off == stream.command_bytes_size);
  CHECK(rec.diagnostics().unresolved_textures == 0u);
}

void TestFm3PixelSnapAndDecoders() {
  // Exact FM3 pixel-snapping math (#363 §1).
  float sx = 0.0f, sy = 0.0f;
  ApplyFm3ViewportPixelSnap(0.0f, 0.0f, 1.0f, 1280.0f, 720.0f, sx, sy);
  CHECK(std::fabs(sx - (-0.5f / 640.0f)) < 1e-6f);
  CHECK(std::fabs(sy - (-0.5f / 360.0f)) < 1e-6f);

  // FM3 CTextureResource decoder (+36/+40 ready, +100 type, +104 source_kind==1,
  // +108 28B MSVC std::string VFS path, +184 CTexture*).
  uint8_t tex_buf[192]{};
  WriteBe32(tex_buf + 36, 4u);
  WriteBe32(tex_buf + 40, 4u);
  WriteBe32(tex_buf + 100, 1u);
  WriteBe32(tex_buf + 104, 1u);
  std::memcpy(tex_buf + 112, "ui/hud.xds", 10);
  WriteBe32(tex_buf + 128, 10u);
  WriteBe32(tex_buf + 132, 15u);
  WriteBe32(tex_buf + 184, 0x41234560u);
  DecodedFm3TextureResource decoded_tex{};
  CHECK(DecodeFm3BigEndianTextureResource(tex_buf, sizeof(tex_buf), nullptr, 256u, 128u,
                                          decoded_tex));
  CHECK(decoded_tex.ready == true);
  CHECK(decoded_tex.tex_type == 1u && decoded_tex.source_kind == 1u);
  CHECK(decoded_tex.path == "ui/hud.xds");
  CHECK(decoded_tex.ctexture_ptr == 0x41234560u);
  CHECK(decoded_tex.is_srgb == false);
  CHECK(decoded_tex.width == 256u && decoded_tex.height == 128u);

  // Xenos IDirect3DTexture9 fetch dword 3 (+40) width/height decoding.
  uint16_t fw = 0u, fh = 0u;
  const uint32_t fetch_512x288 = (512u - 1u) | ((288u - 1u) << 13);
  CHECK(DecodeXenosTexFetchDimensions(fetch_512x288, fw, fh));
  CHECK(fw == 512u && fh == 288u);
  const uint32_t fetch_1280x720 = (1280u - 1u) | ((720u - 1u) << 13);
  CHECK(DecodeXenosTexFetchDimensions(fetch_1280x720, fw, fh));
  CHECK(fw == 1280u && fh == 720u);

  // FM3 TextRenderInfo decoder (verified sub_827AE880 / sub_827A7D38 / sub_827A7980):
  //   +0  28B std::string font_name (+4 SSO/ptr, +20 len, +24 cap)
  //   +28 28B std::wstring text     (+32 SSO/ptr, +48 len, +52 cap)
  //   +56 u32 style_id, +84 BE ARGB, +108 i32/u32 integer size_px (NOT f32!).
  uint8_t txt_buf[128]{};
  std::memcpy(txt_buf + 4, "E", 1);
  WriteBe32(txt_buf + 20, 1u);
  WriteBe32(txt_buf + 24, 15u);
  // Canary in old stale +28/+44/+48 slots MUST NOT corrupt +32/+48/+52 decode!
  WriteBe32(txt_buf + 28, 0xDEADBEEFu);  // 4B MSVC wstring allocator/header at +28
  WriteBe16(txt_buf + 32, '1');
  WriteBe16(txt_buf + 34, '2');
  WriteBe16(txt_buf + 36, '0');
  WriteBe16(txt_buf + 38, ' ');
  WriteBe16(txt_buf + 40, 'M');
  WriteBe16(txt_buf + 42, 'P');
  WriteBe16(txt_buf + 44, 'H');
  WriteBe32(txt_buf + 48, 7u);
  WriteBe32(txt_buf + 52, 7u);
  WriteBe32(txt_buf + 56, 4u);
  WriteBe32(txt_buf + 84, 0xFF00FF80u);
  WriteBe32(txt_buf + 108, 13u);  // 0x0000000D = 13px integer (previously read as 1.82e-44!)
  RecordedTextDraw td{};
  CHECK(DecodeFm3BigEndianTextRenderInfo(txt_buf, sizeof(txt_buf), nullptr, nullptr, 0u, td));
  CHECK(td.font_name == "E");
  CHECK(td.text_utf8 == "120 MPH");
  CHECK(td.text_utf16le.size() == 7u && td.text_utf16le[0] == '1' && td.text_utf16le[6] == 'H');
  CHECK(td.font_style_id == 4u);
  CHECK(td.color_argb == 0xFF00FF80u);
  CHECK(std::fabs(td.size_px - 13.0f) < 1e-5f);
}

void TestFm3CMeshVbIbDecodingAndWire() {
  // Verify FM3 CMesh header (+0 vertex_count, +4 subset_count, +80 subsets_ptr; sub_8270A980).
  uint8_t mesh_hdr[84]{};
  WriteBe32(mesh_hdr + 0, 4u);
  WriteBe32(mesh_hdr + 4, 2u);
  WriteBe32(mesh_hdr + 80, 0x42001000u);
  DecodedFm3CMeshHeader hdr{};
  CHECK(DecodeFm3BigEndianCMeshHeader(mesh_hdr, sizeof(mesh_hdr), hdr));
  CHECK(hdr.vertex_count == 4u && hdr.subset_count == 2u && hdr.subsets_ptr == 0x42001000u);

  // Big-endian 4 x 32B vertices -> little-endian wire payload.
  std::vector<uint8_t> vb_be(4u * 32u, 0u);
  WriteBeF32(vb_be.data() + 0u * 32u + 0u, -10.5f);
  WriteBeF32(vb_be.data() + 0u * 32u + 24u, 0.25f);
  WriteBeF32(vb_be.data() + 3u * 32u + 4u, 42.0f);
  WriteBeF32(vb_be.data() + 3u * 32u + 28u, 0.75f);
  std::vector<uint8_t> vb_le;
  CHECK(DecodeBigEndianVbToLe(vb_be.data(), vb_be.size(), 32u, 4u, vb_le));
  CHECK(vb_le.size() == 4u * 32u);
  float v0x = 0.0f, v0u = 0.0f, v3y = 0.0f, v3v = 0.0f;
  std::memcpy(&v0x, vb_le.data() + 0u, 4u);
  std::memcpy(&v0u, vb_le.data() + 24u, 4u);
  std::memcpy(&v3y, vb_le.data() + 3u * 32u + 4u, 4u);
  std::memcpy(&v3v, vb_le.data() + 3u * 32u + 28u, 4u);
  CHECK(std::fabs(v0x - (-10.5f)) < 1e-6f);
  CHECK(std::fabs(v0u - 0.25f) < 1e-6f);
  CHECK(std::fabs(v3y - 42.0f) < 1e-6f);
  CHECK(std::fabs(v3v - 0.75f) < 1e-6f);

  // Big-endian 16-bit and 32-bit index buffers -> little-endian + max_idx.
  uint8_t ib16_be[12]{};
  const uint16_t idx16_vals[6] = {0u, 1u, 2u, 0u, 2u, 3u};
  for (int i = 0; i < 6; ++i) WriteBe16(ib16_be + i * 2, idx16_vals[i]);
  std::vector<uint8_t> ib16_le;
  uint32_t max16 = 0u;
  CHECK(DecodeBigEndianIbToLe(ib16_be, sizeof(ib16_be), 6u, false, ib16_le, max16));
  CHECK(max16 == 3u && ib16_le.size() == 12u);
  uint16_t last16 = 0u;
  std::memcpy(&last16, ib16_le.data() + 10u, 2u);
  CHECK(last16 == 3u);

  uint8_t ib32_be[12]{};
  WriteBe32(ib32_be + 0, 1u);
  WriteBe32(ib32_be + 4, 2u);
  WriteBe32(ib32_be + 8, 5u);
  std::vector<uint8_t> ib32_le;
  uint32_t max32 = 0u;
  CHECK(DecodeBigEndianIbToLe(ib32_be, sizeof(ib32_be), 3u, true, ib32_le, max32));
  CHECK(max32 == 5u && ib32_le.size() == 12u);
  uint32_t last32 = 0u;
  std::memcpy(&last32, ib32_le.data() + 8u, 4u);
  CHECK(last32 == 5u);

  // End-to-end DrawMeshWithGeometry -> canonical ShiftUi4CmdDrawFfMesh wire unpacking.
  Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
  rec.ResetFrame(99u, 1280u, 720u);
  reg.RegisterXds(0x41300000ull, "media/ui/textures/hud_bg.xds", false, 512u, 256u);
  rec.BeginRender(false, 0u);
  rec.SetTexture(false, 0u, 0x41300000ull, true);
  rec.SetTextureColorOp(false, 0u, 4u, 2u, 1u);
  rec.DrawMeshWithGeometry(false, 0x42000000ull, 0x42001004ull, 0u, 2u, 4u, vb_le, 6u, false,
                           ib16_le);
  // Metadata-only DrawMesh (0 verts) MUST be omitted identically from BOTH wire & JSON (L1 = 0).
  rec.DrawMesh(false, 0x42009999ull, 0u);
  // Empty-string DrawText MUST also be omitted identically from BOTH wire & JSON (L1 = 0).
  RecordedTextDraw empty_td{};
  empty_td.font_name = "E";
  rec.DrawText(false, empty_td);
  // Zero-vertex overlay MUST also be omitted identically from BOTH wire & JSON (L1 = 0).
  RecordedOverlayDraw empty_ov{};
  empty_ov.prim_type = "line";
  empty_ov.vertex_count = 0u;
  rec.OverlayDraw(empty_ov);
  rec.EndRender(false, 0u);

  const auto stream = rec.BuildCommandStream(0u);
  CHECK(stream.command_count == 3u);  // BEGIN_PASS + DRAW_FF_MESH (real VB/IB) + END_PASS
  std::vector<ShiftUi4CmdOpcode> ops;
  CHECK(Ui4CommandRecorder::ParseBinaryStreamOpcodes(stream, ops));
  CHECK(ops.size() == 3u && ops[1] == SHIFT_UI4_CMD_DRAW_FF_MESH);

  uint32_t off = sizeof(ShiftUi4CmdBeginPass);
  ShiftUi4CmdDrawFfMesh dm{};
  std::memcpy(&dm, stream.command_bytes + off, sizeof(dm));
  CHECK(dm.vertex_count == 4u && dm.index_count == 6u && dm.stage_count == 1u);
  const uint32_t stage_off = off + sizeof(ShiftUi4CmdDrawFfMesh);
  ShiftUi4TexStageState st0{};
  std::memcpy(&st0, stream.command_bytes + stage_off, sizeof(st0));
  // Default FM3 UI4 sampler addressing MUST be CLAMP (2) so negative UV gradients (RESUME bar) stay solid.
  CHECK(st0.addr_u == 2u && st0.addr_v == 2u);
  const uint32_t plen_off = stage_off + sizeof(ShiftUi4TexStageState);
  uint32_t plen = 0u;
  std::memcpy(&plen, stream.command_bytes + plen_off, sizeof(plen));
  const std::string expected_path = "media/ui/textures/hud_bg.xds";
  CHECK(plen == expected_path.size());
  const std::string wire_path(reinterpret_cast<const char*>(stream.command_bytes + plen_off + 4u),
                              plen);
  CHECK(wire_path == expected_path);
  uint32_t vb_off = plen_off + 4u + plen;
  vb_off = (vb_off + 3u) & ~3u;
  float wire_v0x = 0.0f;
  std::memcpy(&wire_v0x, stream.command_bytes + vb_off, 4u);
  CHECK(std::fabs(wire_v0x - (-10.5f)) < 1e-6f);
  const uint32_t ib_off = vb_off + 4u * 32u;
  uint16_t wire_i5 = 0u;
  std::memcpy(&wire_i5, stream.command_bytes + ib_off + 10u, 2u);
  CHECK(wire_i5 == 3u);

  // JSON export must retain vertex_count/index_count AND the real VFS path,
  // AND filter zero-vertex mesh / empty text / zero-vertex overlay identically (L1 = 0 parity).
  const std::string json = rec.ExportFrameJson();
  CHECK(json.find("\"vertex_count\":4") != std::string::npos);
  CHECK(json.find("\"index_count\":6") != std::string::npos);
  CHECK(json.find("media/ui/textures/hud_bg.xds") != std::string::npos);
  CHECK(json.find("\"vertex_count\":0") == std::string::npos);
  CHECK(json.find("\"DRAW_TEXT\"") == std::string::npos);
  CHECK(json.find("\"DRAW_OVERLAY\"") == std::string::npos);
}

void TestLinearMaterialAndNativeElideContract() {
  // Zero double-linearization: SetMaterial MUST always emit is_linear_input == 1u
  // (whether bypass_srgb_decode is false or true, since SrgbToLinearRgba already ran).
  Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
  rec.ResetFrame(77u, 1280u, 720u);
  const float amb[4] = {0.5f, 0.5f, 0.5f, 1.0f};
  const float diff[4] = {0.956f, 0.0f, 0.127f, 1.0f};
  const float emis[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  const float spec[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  const float blur[2] = {0.0f, 0.0f};
  rec.BeginRender(false, 0u);
  rec.SetMaterial(false, amb, diff, emis, spec, 1.0f, 1.0f, blur, false,
                  /*bypass_srgb_decode=*/false);
  std::vector<uint8_t> vb(3u * 32u, 0u);
  rec.DrawPrimitiveWithGeometry(false, 4u, 0u, 1u, 3u, vb);
  rec.EndRender(false, 0u);
  const auto stream = rec.BuildCommandStream(0u);
  CHECK(stream.command_count == 3u);
  ShiftUi4CmdDrawFfMesh dm{};
  std::memcpy(&dm, stream.command_bytes + sizeof(ShiftUi4CmdBeginPass), sizeof(dm));
  CHECK(dm.material.is_linear_input == 1u);
  CHECK(dm.material.diffuse[0] < 0.956f && dm.material.diffuse[0] > 0.85f);

  // Wave P2-5 cobalt_ui4_native_elide contract + negative controls:
  auto& bridge = Ui4PassiveBridge::Instance();
  bridge.SetNativeElideForTesting(false);
  bridge.SetNativeExecutorReady(false);
  bridge.ResetElideCounters();
  // Default OFF preserves compare=5 Xenos oracle.
  CHECK(bridge.IsNativeElideEnabled() == false);
  CHECK(bridge.IsCaptureEnabled() == false);
  bridge.RecordXenosDrawSubmitted();
  CHECK(bridge.xenos_ui4_draws_submitted() == 1u && bridge.xenos_ui4_draws_elided() == 0u);

  // Negative control: elide=true MUST NOT elide before native executor is ready (menus/loading).
  bridge.SetNativeElideForTesting(true);
  CHECK(bridge.IsCaptureEnabled() == true);
  CHECK(bridge.IsNativeElideEnabled() == false);

  // Positive control: elide=true + native_ready elides Xenos D3D9 UI4 draws cleanly.
  bridge.ResetElideCounters();
  bridge.SetNativeExecutorReady(true);
  CHECK(bridge.IsNativeElideEnabled() == true);
  if (bridge.IsNativeElideEnabled()) {
    bridge.RecordXenosDrawElided();
  } else {
    bridge.RecordXenosDrawSubmitted();
  }
  CHECK(bridge.xenos_ui4_draws_submitted() == 0u && bridge.xenos_ui4_draws_elided() == 1u);
  bridge.SetNativeElideForTesting(false);
  bridge.SetNativeExecutorReady(false);
  bridge.ResetElideCounters();
  CHECK(bridge.IsNativeElideEnabled() == false);
}

void TestFm3OverlayCaptureTransformAndCmdBufReplay() {
  // Helper to pack one 16B big-endian COverlayRenderer vertex (POS3 + D3DCOLOR).
  auto append_be_vtx = [](std::vector<uint8_t>& buf, float x, float y, float z, uint32_t argb) {
    const size_t off = buf.size();
    buf.resize(off + 16u);
    WriteBeF32(buf.data() + off + 0u, x);
    WriteBeF32(buf.data() + off + 4u, y);
    WriteBeF32(buf.data() + off + 8u, z);
    WriteBe32(buf.data() + off + 12u, argb);
  };

  // 1. FM3 RenderLineStrip (sub_827ACFF0): D3DPT_TRIANGLESTRIP (6) with border strip (4 verts) +
  //    2-vertex degenerate stitch bridge + inner fill strip (4 verts) -> 4 valid triangles = 12 verts.
  std::vector<uint8_t> strip_be;
  constexpr uint32_t kBorderColor = 0xFF101010u;
  constexpr uint32_t kFillColor = 0xFFE8E8E8u;
  append_be_vtx(strip_be, 100.0f, 100.0f, 0.0f, kBorderColor);
  append_be_vtx(strip_be, 100.0f, 112.0f, 0.0f, kBorderColor);
  append_be_vtx(strip_be, 200.0f, 100.0f, 0.0f, kBorderColor);
  append_be_vtx(strip_be, 200.0f, 112.0f, 0.0f, kBorderColor);
  // Degenerate bridge (exact loc_827AD738 pattern: repeats last border vert & first fill vert).
  append_be_vtx(strip_be, 200.0f, 112.0f, 0.0f, kBorderColor);
  append_be_vtx(strip_be, 100.0f, 103.0f, 0.0f, kFillColor);
  // Inner track fill strip (4 verts).
  append_be_vtx(strip_be, 100.0f, 103.0f, 0.0f, kFillColor);
  append_be_vtx(strip_be, 100.0f, 109.0f, 0.0f, kFillColor);
  append_be_vtx(strip_be, 200.0f, 103.0f, 0.0f, kFillColor);
  append_be_vtx(strip_be, 200.0f, 109.0f, 0.0f, kFillColor);

  std::vector<uint8_t> strip_le;
  uint32_t strip_vtx_cnt = 0u;
  std::string strip_prim;
  CHECK(DecodeFm3OverlayVerticesBeToLe(strip_be.data(), strip_be.size(), 6u, 10u, 16u, strip_le,
                                       strip_vtx_cnt, strip_prim));
  CHECK(strip_prim == "quad");  // wire 1 -> SHIFT_UI4_PRIM_TRIANGLELIST
  CHECK(strip_vtx_cnt == 12u);  // 2 border tris + 2 inner tris; degenerate bridge tris stripped!
  CHECK(strip_le.size() == 12u * 16u);
  float vx = 0.0f, vy = 0.0f;
  uint32_t vcol = 0u;
  std::memcpy(&vx, strip_le.data() + 0u, 4u);
  std::memcpy(&vy, strip_le.data() + 4u, 4u);
  std::memcpy(&vcol, strip_le.data() + 12u, 4u);
  CHECK(std::fabs(vx - 100.0f) < 1e-6f && std::fabs(vy - 100.0f) < 1e-6f);
  CHECK(vcol == kBorderColor);
  std::memcpy(&vcol, strip_le.data() + 6u * 16u + 12u, 4u);
  CHECK(vcol == kFillColor);

  // 2. FM3 RenderLine / RenderQuad filled (sub_827ABAD0): D3DPT_TRIANGLEFAN (5) 4 verts -> 6 verts.
  std::vector<uint8_t> quad_be;
  constexpr uint32_t kPlayerArrowGreen = 0xFF00E040u;
  append_be_vtx(quad_be, 150.0f, 100.0f, 0.0f, kPlayerArrowGreen);
  append_be_vtx(quad_be, 160.0f, 120.0f, 0.0f, kPlayerArrowGreen);
  append_be_vtx(quad_be, 150.0f, 115.0f, 0.0f, kPlayerArrowGreen);
  append_be_vtx(quad_be, 140.0f, 120.0f, 0.0f, kPlayerArrowGreen);
  std::vector<uint8_t> quad_le;
  uint32_t quad_vtx_cnt = 0u;
  std::string quad_prim;
  CHECK(DecodeFm3OverlayVerticesBeToLe(quad_be.data(), quad_be.size(), 5u, 4u, 16u, quad_le,
                                       quad_vtx_cnt, quad_prim));
  CHECK(quad_prim == "quad" && quad_vtx_cnt == 6u && quad_le.size() == 6u * 16u);
  uint32_t arrow_col = 0u;
  std::memcpy(&arrow_col, quad_le.data() + 12u, 4u);
  CHECK(arrow_col == kPlayerArrowGreen);

  // 3. Transform math (sub_827AB038 + sub_827ACD20): verify pixel -> Vulkan/GLSL clip space
  //    both with zero PlayCommandBuffer offset and with live NDC (dx, dy) translation.
  float gl_mat[16]{};
  BuildFm3OverlayGlTransform(nullptr, 1280.0f, 720.0f, 0.0f, 0.0f, gl_mat);
  auto mul_gl = [](const float m[16], float x, float y, float z, float& ox, float& oy) {
    ox = m[0] * x + m[4] * y + m[8] * z + m[12];
    oy = m[1] * x + m[5] * y + m[9] * z + m[13];
  };
  float cx = 0.0f, cy = 0.0f;
  mul_gl(gl_mat, 0.0f, 0.0f, 0.0f, cx, cy);
  CHECK(std::fabs(cx - (-1.0f)) < 1e-6f && std::fabs(cy - 1.0f) < 1e-6f);
  mul_gl(gl_mat, 640.0f, 360.0f, 0.0f, cx, cy);
  CHECK(std::fabs(cx) < 1e-6f && std::fabs(cy) < 1e-6f);
  mul_gl(gl_mat, 1280.0f, 720.0f, 0.0f, cx, cy);
  CHECK(std::fabs(cx - 1.0f) < 1e-6f && std::fabs(cy - (-1.0f)) < 1e-6f);

  // PlayCommandBuffer (dx_ndc = +0.5, dy_ndc = -0.25) shifts pixel (640,360) by ~(+0.5, -0.25) NDC.
  float shifted_gl[16]{};
  BuildFm3OverlayGlTransform(nullptr, 1280.0f, 720.0f, 0.5f, -0.25f, shifted_gl);
  mul_gl(shifted_gl, 640.0f, 360.0f, 0.0f, cx, cy);
  CHECK(std::fabs(cx - (0.5f * 1279.0f / 1280.0f)) < 1e-5f);
  CHECK(std::fabs(cy - (-0.25f * 719.0f / 720.0f)) < 1e-5f);

  // 4. End-to-end RecordBegin -> OverlayDraw -> RecordEnd -> PlayCommandBuffer(id, shifted_gl, rs)
  //    + immediate player arrow draw -> canonical binary ShiftUi4CmdDrawOverlay + JSON L1 = 0 parity.
  Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
  rec.ResetFrame(10u, 1280u, 720u);
  const ShiftUi4RenderState rs = MakeFm3OverlayRenderState(0.0f, 0.0f, 1280.0f, 720.0f, 0.0f, 1.0f, false);
  CHECK(rs.alpha_blend_enable == 1u && rs.src_blend == 6u && rs.dst_blend == 7u && rs.cull_mode == 1u);

  // FM3 track minimap uses cmdbuf_id == 0 (first SetupCommandBuffer key); verify 0 is NOT treated as inactive!
  constexpr uint64_t kMinimapCmdBuf = 0u;
  rec.OverlayRecordBegin(kMinimapCmdBuf);
  RecordedOverlayDraw minimap_strip{};
  minimap_strip.prim_type = strip_prim;
  minimap_strip.vertex_count = strip_vtx_cnt;
  minimap_strip.vertex_stride = 16u;
  minimap_strip.vertex_bytes = strip_le;
  std::memcpy(minimap_strip.transform, gl_mat, sizeof(gl_mat));
  minimap_strip.rs = rs;
  rec.OverlayDraw(minimap_strip);
  rec.OverlayRecordEnd(0u);

  // Next frame: overlay_cmdbufs_ persists across ResetFrame and replays with live shifted_gl!
  rec.ResetFrame(11u, 1280u, 720u);
  rec.OverlayPlayCommandBuffer(kMinimapCmdBuf, shifted_gl, &rs);
  RecordedOverlayDraw player_arrow{};
  player_arrow.prim_type = quad_prim;
  player_arrow.vertex_count = quad_vtx_cnt;
  player_arrow.vertex_stride = 16u;
  player_arrow.vertex_bytes = quad_le;
  std::memcpy(player_arrow.transform, gl_mat, sizeof(gl_mat));
  player_arrow.rs = rs;
  rec.OverlayDraw(player_arrow);

  const auto stream = rec.BuildCommandStream(0u);
  CHECK(stream.command_count == 2u);
  std::vector<ShiftUi4CmdOpcode> ops;
  CHECK(Ui4CommandRecorder::ParseBinaryStreamOpcodes(stream, ops));
  CHECK(ops.size() == 2u && ops[0] == SHIFT_UI4_CMD_DRAW_OVERLAY &&
        ops[1] == SHIFT_UI4_CMD_DRAW_OVERLAY);

  ShiftUi4CmdDrawOverlay d0{};
  std::memcpy(&d0, stream.command_bytes, sizeof(d0));
  CHECK(d0.prim_type == 1u && d0.vertex_count == 12u && d0.vertex_stride == 16u);
  CHECK(d0.rs.src_blend == 6u && d0.rs.dst_blend == 7u && d0.rs.cull_mode == 1u);
  CHECK(std::fabs(d0.transform[12] - shifted_gl[12]) < 1e-6f);
  uint32_t wire_col0 = 0u;
  std::memcpy(&wire_col0, stream.command_bytes + sizeof(d0) + 12u, 4u);
  CHECK(wire_col0 == kBorderColor);

  ShiftUi4CmdDrawOverlay d1{};
  std::memcpy(&d1, stream.command_bytes + d0.hdr.total_bytes, sizeof(d1));
  CHECK(d1.prim_type == 1u && d1.vertex_count == 6u && d1.vertex_stride == 16u);
  uint32_t wire_arrow_col = 0u;
  std::memcpy(&wire_arrow_col, stream.command_bytes + d0.hdr.total_bytes + sizeof(d1) + 12u, 4u);
  CHECK(wire_arrow_col == kPlayerArrowGreen);

  const std::string json = rec.ExportFrameJson();
  CHECK(json.find("\"vertex_count\":12") != std::string::npos);
  CHECK(json.find("\"vertex_count\":6") != std::string::npos);

  // 5. Negative controls: degenerate / truncated / wrong-stride overlay buffers MUST fail cleanly.
  std::vector<uint8_t> bad_out;
  uint32_t bad_cnt = 0u;
  std::string bad_prim;
  // Too few vertices for TRIANGLESTRIP (< 3).
  CHECK(!DecodeFm3OverlayVerticesBeToLe(strip_be.data(), 32u, 6u, 2u, 16u, bad_out, bad_cnt,
                                        bad_prim));
  CHECK(bad_cnt == 0u);
  // Truncated byte buffer (< vertex_count * 16).
  CHECK(!DecodeFm3OverlayVerticesBeToLe(strip_be.data(), 40u, 6u, 4u, 16u, bad_out, bad_cnt,
                                        bad_prim));
  // Wrong stride (32 instead of FM3 16B overlay stride).
  CHECK(!DecodeFm3OverlayVerticesBeToLe(strip_be.data(), strip_be.size(), 6u, 4u, 32u, bad_out,
                                        bad_cnt, bad_prim));
  // All-degenerate strip (3 identical points) MUST yield 0 triangles and return false.
  std::vector<uint8_t> degen_be;
  append_be_vtx(degen_be, 5.0f, 5.0f, 0.0f, 0xFFFFFFFFu);
  append_be_vtx(degen_be, 5.0f, 5.0f, 0.0f, 0xFFFFFFFFu);
  append_be_vtx(degen_be, 5.0f, 5.0f, 0.0f, 0xFFFFFFFFu);
  CHECK(!DecodeFm3OverlayVerticesBeToLe(degen_be.data(), degen_be.size(), 6u, 3u, 16u, bad_out,
                                        bad_cnt, bad_prim));
  CHECK(bad_cnt == 0u);
}

void TestNegativeControls() {
  // Zero silent fallbacks: unknown guest texture handle MUST increment unresolved counter.
  Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
  rec.ResetFrame(1u, 1280u, 720u);
  rec.SetTexture(/*is_cmd=*/false, 0u, 0xDEADBEEFull, /*resource_ready=*/true);
  CHECK(reg.unresolved_count() == 1u);
  CHECK(rec.diagnostics().unresolved_textures == 1u);

  // Negative control: CTextureResource with state_a != 4 must report ready == false.
  uint8_t bad_tex[192]{};
  WriteBe32(bad_tex + 36, 2u);
  WriteBe32(bad_tex + 40, 4u);
  DecodedFm3TextureResource out{};
  CHECK(DecodeFm3BigEndianTextureResource(bad_tex, sizeof(bad_tex), nullptr, 0u, 0u, out));
  CHECK(out.ready == false);

  // Negative control: CTextureResource with source_kind != 1 must NOT misread path from +108.
  uint8_t rtt_tex[192]{};
  WriteBe32(rtt_tex + 36, 4u);
  WriteBe32(rtt_tex + 40, 4u);
  WriteBe32(rtt_tex + 104, 3u);  // render-target / procedural, NOT file-backed (1)
  std::memcpy(rtt_tex + 112, "bogus.xds", 9);
  WriteBe32(rtt_tex + 128, 9u);
  WriteBe32(rtt_tex + 132, 15u);
  DecodedFm3TextureResource rtt_out{};
  CHECK(DecodeFm3BigEndianTextureResource(rtt_tex, sizeof(rtt_tex), nullptr, 512u, 288u, rtt_out));
  CHECK(rtt_out.ready == true && rtt_out.path.empty());

  // Negative control: truncated CMesh header, VB, or IB MUST be rejected.
  DecodedFm3CMeshHeader bad_hdr{};
  uint8_t tiny_buf[16]{};
  CHECK(!DecodeFm3BigEndianCMeshHeader(tiny_buf, sizeof(tiny_buf), bad_hdr));
  std::vector<uint8_t> bad_vb, bad_ib;
  uint32_t bad_max = 0u;
  CHECK(!DecodeBigEndianVbToLe(tiny_buf, sizeof(tiny_buf), 32u, 2u, bad_vb));
  CHECK(!DecodeBigEndianIbToLe(tiny_buf, sizeof(tiny_buf), 12u, false, bad_ib, bad_max));

  // Negative control: truncated binary wire stream MUST fail ParseBinaryStreamOpcodes.
  ShiftUi4FixedFuncCommandStream bad_stream{};
  bad_stream.abi_version = SHIFT_UI4_COMMAND_STREAM_ABI_VERSION;
  bad_stream.command_count = 1u;
  uint8_t trunc_bytes[4]{1u, 0u, 0u, 0u};
  bad_stream.command_bytes = trunc_bytes;
  bad_stream.command_bytes_size = sizeof(trunc_bytes);
  std::vector<ShiftUi4CmdOpcode> ops;
  CHECK(!Ui4CommandRecorder::ParseBinaryStreamOpcodes(bad_stream, ops));
}

void TestRenderThreadDigitalGaugeRttAndViewportIsolation() {
  // 1. Verify exact X360 IDirect3DSurface9 + 36 packed size word decoder (sub_824B3E00):
  //    width = ((word >> 18) & 0x3FFF) + 1, height = ((word >> 3) & 0x7FFF) + 1.
  const uint32_t word_512x288 = ((512u - 1u) << 18u) | ((288u - 1u) << 3u) | 0x3u;
  uint32_t w = 0u, h = 0u;
  CHECK(DecodeX360SurfaceSizeWord(word_512x288, w, h));
  CHECK(w == 512u && h == 288u);

  const uint32_t word_1280x720 = ((1280u - 1u) << 18u) | ((720u - 1u) << 3u);
  CHECK(DecodeX360SurfaceSizeWord(word_1280x720, w, h));
  CHECK(w == 1280u && h == 720u);

  // Negative control: mutating height bits must NOT match 512x288.
  const uint32_t word_corrupt = word_512x288 ^ (1u << 3u);
  CHECK(DecodeX360SurfaceSizeWord(word_corrupt, w, h));
  CHECK(!(w == 512u && h == 288u));

  // 2. Verify Render-thread pass promotion (512x288 DigitalGaugeTexture RTT) AND
  //    strict viewport restoration for the subsequent Main HUD pass (1280x720).
  auto& bridge = Ui4PassiveBridge::Instance();
  auto& rec = bridge.recorder();
  rec.ResetFrame(3045u, 1280u, 720u);
  constexpr uint64_t kGaugeRtt = 0x2E3D5A00ull;
  bridge.SetRegisteredDigitalGaugeRt(kGaugeRtt);
  CHECK(bridge.RegisteredDigitalGaugeRt() == kGaugeRtt);

  // Pass 1: Render thread starts BeginRender -> SetViewport(0,0,512,288) promotes pass to RTT.
  rec.BeginRender(/*is_cmd=*/false, 0u, 0u, 0u, 0u, 0u, 0u);
  CHECK(rec.PromoteActivePassToDigitalGaugeRtt(kGaugeRtt, 512u, 288u, 0u, SHIFT_UI4_CLEAR_COLOR));
  rec.SetViewport(/*is_cmd=*/false, 0.0f, 0.0f, 512.0f, 288.0f, 0.0f, 1.0f);
  std::vector<uint8_t> vb(3u * 32u, 0u);
  rec.DrawPrimitiveWithGeometry(/*is_cmd=*/false, 4u, 0u, 1u, 3u, vb);
  bridge.EndDigitalGaugeRttPass(/*restore_w=*/1280.0f, /*restore_h=*/720.0f);

  // Pass 2: Main HUD pass with NO explicit SetViewport must inherit 1280x720, NOT 512x288!
  rec.BeginRender(/*is_cmd=*/false, 0u, 0u, 0u, 0u, 0u, 0u);
  rec.DrawPrimitiveWithGeometry(/*is_cmd=*/false, 4u, 0u, 1u, 3u, vb);

  // Negative control: PromoteActivePassToDigitalGaugeRtt AFTER a draw was already emitted
  // in Pass 2 MUST fail and leave Pass 2 as Main HUD (rt_target_id == 0, pass_mode == 0).
  CHECK(!rec.PromoteActivePassToDigitalGaugeRtt(kGaugeRtt, 512u, 288u, 0u, SHIFT_UI4_CLEAR_COLOR));
  rec.EndRender(/*is_cmd=*/false, 0u);

  const auto stream = rec.BuildCommandStream(0u);
  CHECK(stream.command_bytes != nullptr && stream.command_bytes_size > 0u);

  // Parse binary wire stream and verify exact pass metadata + draw viewports.
  size_t cursor = 0u;
  int pass_idx = 0;
  int draw_idx = 0;
  while (cursor + sizeof(ShiftUi4CmdHeader) <= stream.command_bytes_size) {
    ShiftUi4CmdHeader hdr{};
    std::memcpy(&hdr, stream.command_bytes + cursor, sizeof(hdr));
    CHECK(hdr.total_bytes >= sizeof(ShiftUi4CmdHeader));
    if (hdr.opcode == SHIFT_UI4_CMD_BEGIN_PASS) {
      ShiftUi4CmdBeginPass bp{};
      std::memcpy(&bp, stream.command_bytes + cursor, sizeof(bp));
      if (pass_idx == 0) {
        CHECK(bp.rt_target_id == kGaugeRtt);
        CHECK(bp.rt_width == 512u && bp.rt_height == 288u);
        CHECK(bp.pass_mode == 1u);
        CHECK((bp.clear_flags & SHIFT_UI4_CLEAR_COLOR) != 0u);
      } else if (pass_idx == 1) {
        CHECK(bp.rt_target_id == 0u);
        CHECK(bp.pass_mode == 0u);
      }
      ++pass_idx;
    } else if (hdr.opcode == SHIFT_UI4_CMD_DRAW_FF_MESH) {
      ShiftUi4CmdDrawFfMesh dm{};
      std::memcpy(&dm, stream.command_bytes + cursor, sizeof(dm));
      if (draw_idx == 0) {
        CHECK(dm.rs.viewport[2] == 512.0f && dm.rs.viewport[3] == 288.0f);
      } else if (draw_idx == 1) {
        CHECK(dm.rs.viewport[2] == 1280.0f && dm.rs.viewport[3] == 720.0f);
      }
      ++draw_idx;
    }
    cursor += hdr.total_bytes;
  }
  CHECK(pass_idx == 2);
  CHECK(draw_idx == 2);
  bridge.SetRegisteredDigitalGaugeRt(0u);
  rec.ResetFrame(0u, 1280u, 720u);
}

void TestUi4StreamLatchDt0AndNegativeControls() {
  using cobalt::native_renderer::forzatech_bridge::Ui4StreamLatchRing;
  Ui4StreamLatchRing<ShiftUi4FixedFuncCommandStream> latch;

  auto make_stream = [](uint32_t frame_idx, uint32_t cmd_count, std::vector<uint8_t>& buf,
                        uint8_t tag) {
    ShiftUi4FixedFuncCommandStream s{};
    s.abi_version = SHIFT_UI4_COMMAND_STREAM_ABI_VERSION;
    s.frame_index = frame_idx;
    s.command_count = cmd_count;
    if (cmd_count > 0u) {
      buf.assign(16u, tag);
      s.command_bytes = buf.data();
      s.command_bytes_size = static_cast<uint32_t>(buf.size());
    } else {
      buf.clear();
    }
    return s;
  };

  std::vector<uint8_t> b, out_b;
  ShiftUi4FixedFuncCommandStream out{};

  // Publish frames 100..103 (guest 3 frames ahead of lockstep consumer at 100).
  latch.Publish(make_stream(100u, 1u, b, 0xA0u));
  latch.Publish(make_stream(101u, 1u, b, 0xA1u));
  latch.Publish(make_stream(102u, 1u, b, 0xA2u));
  latch.Publish(make_stream(103u, 1u, b, 0xA3u));
  CHECK(latch.SelectForFrame(100u, true, out, out_b));
  CHECK(out.frame_index == 100u && out_b.size() == 16u && out_b[0] == 0xA0u);
  CHECK(latch.Stats().exact_hits == 1u);

  // NC1: future-only frames MUST be rejected in lockstep mode (zero future leak).
  latch.Reset();
  latch.Publish(make_stream(201u, 1u, b, 0xB1u));
  CHECK(!latch.SelectForFrame(200u, true, out, out_b));
  CHECK(latch.Stats().future_rejected == 1u);
  // Free-running mode (compare=0) may fall back to latest.
  CHECK(latch.SelectForFrame(200u, false, out, out_b));
  CHECK(latch.Stats().latest_fallbacks == 1u);

  // NC2: explicit empty stream at N latches cleanly instead of resurrecting N-1.
  latch.Publish(make_stream(202u, 0u, b, 0x00u));
  CHECK(latch.SelectForFrame(202u, true, out, out_b));
  CHECK(out.frame_index == 202u && out.command_count == 0u && out_b.empty());

  // NC3: missing frame 204 falls back strictly to 203 (<= target), never 205.
  latch.Publish(make_stream(203u, 1u, b, 0xB3u));
  latch.Publish(make_stream(205u, 1u, b, 0xB5u));
  CHECK(latch.SelectForFrame(204u, true, out, out_b));
  CHECK(out.frame_index == 203u && out_b[0] == 0xB3u);
  CHECK(latch.Stats().older_fallbacks == 1u);

  // Wraparound over 40 frames (32-slot ring).
  for (uint32_t fi = 300u; fi < 340u; ++fi) {
    latch.Publish(make_stream(fi, 1u, b, static_cast<uint8_t>(fi & 0xFFu)));
  }
  CHECK(latch.SelectForFrame(339u, true, out, out_b));
  CHECK(out.frame_index == 339u && out_b[0] == static_cast<uint8_t>(339u & 0xFFu));
}

void TestAtomicUi4PassAndCommandGroupCommit() {
  Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
  rec.ResetFrame(10u, 1280u, 720u);

  std::vector<uint8_t> vb(3u * 32u, 0u);
  // Commit slot 0 (1 draw), then start re-recording slot 0 without finishing.
  rec.BeginCommandGroup(0u);
  rec.DrawPrimitiveWithGeometry(true, 4u, 0u, 1u, 3u, vb);
  rec.EndCommandGroup();

  // Record 11 more slots so record_index_ wraps back to slot 0 while committed slot 0 is live.
  for (int i = 1; i < 12; ++i) {
    rec.BeginCommandGroup(0u);
    rec.DrawPrimitiveWithGeometry(true, 4u, 0u, 1u, 3u, vb);
    rec.EndCommandGroup();
  }
  // Begin overwriting slot 0 (staging ONLY) — PlayCommandGroup must read committed slot 0 intact!
  rec.BeginCommandGroup(0u);
  rec.DrawPrimitiveWithGeometry(true, 4u, 0u, 1u, 3u, vb);
  rec.PlayCommandGroup();
  CHECK(rec.diagnostics().torn_group_avoided == 1u);
  CHECK(rec.commands().size() == 3u);  // BEGIN_PASS + DRAW + END_PASS
  // Negative control: consume-on-playback prevents 2x/3x stacking on repeated replay of slot 0.
  rec.EndCommandGroup();

  // Immediate-pass staging: mid-pass BuildCommandStream must NOT expose half-built pass,
  // and ResetFrame must clear unbalanced staging so draws never stack across frames.
  rec.ResetFrame(11u, 1280u, 720u);
  rec.BeginRender(false, 0u, 0u, 0u, 0u, 0u, 0u);
  rec.DrawPrimitiveWithGeometry(false, 4u, 0u, 1u, 3u, vb);
  auto mid = rec.BuildCommandStream(0u);
  CHECK(mid.command_count == 0u);
  CHECK(rec.diagnostics().torn_pass_deferred == 1u);
  rec.EndRender(false, 0u);
  auto full = rec.BuildCommandStream(0u);
  CHECK(full.command_count == 3u);  // BEGIN_PASS + DRAW + END_PASS committed atomically

  // Unbalanced BeginRender cleared cleanly on ResetFrame (zero 2x/3x carryover!).
  rec.ResetFrame(12u, 1280u, 720u);
  rec.BeginRender(false, 0u, 0u, 0u, 0u, 0u, 0u);
  rec.DrawPrimitiveWithGeometry(false, 4u, 0u, 1u, 3u, vb);
  rec.ResetFrame(13u, 1280u, 720u);
  rec.BeginRender(false, 0u, 0u, 0u, 0u, 0u, 0u);
  CHECK(rec.PromoteActivePassToDigitalGaugeRtt(0x2E3D5A00ull, 512u, 288u, 0u,
                                               SHIFT_UI4_CLEAR_COLOR));
  rec.DrawPrimitiveWithGeometry(false, 4u, 0u, 1u, 3u, vb);
  rec.EndRender(false, 0x2E3D5A00ull);
  auto s13 = rec.BuildCommandStream(0u);
  CHECK(s13.command_count == 3u);  // Strictly 1x draw in frame 13, promoted RTT intact!
}

void TestClearZBufferOpcodeAndAlphaFuncRoundTrip() {
  // (a) Verify FM3 UC sub_827ADE88 skip guard + negative controls (skip==1 or null d3d_dev).
  CHECK(ShouldEmitFm3ClearZBuffer(/*d3d_dev=*/0x40000000u, /*skip=*/0u) == true);
  CHECK(ShouldEmitFm3ClearZBuffer(/*d3d_dev=*/0x40000000u, /*skip=*/1u) == false);
  CHECK(ShouldEmitFm3ClearZBuffer(/*d3d_dev=*/0u, /*skip=*/0u) == false);

  // Verify non-colliding opcodes: UPLOAD_RGBA_TEX=9, CLEAR_DEPTH=10, OFFSCREEN_RTT=11.
  CHECK(static_cast<uint32_t>(SHIFT_UI4_CMD_CLEAR_DEPTH_OP) == 10u);
  CHECK(static_cast<uint32_t>(SHIFT_UI4_CMD_OFFSCREEN_RTT) == 11u);
  CHECK(sizeof(CobaltUi4CmdClearDepthWire) == 16u);

  Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
  rec.ResetFrame(77u, 1280u, 720u);

  rec.BeginRender(false, 0u, 0u, 0u, 0u, 0u, 0u);
  // (b) Verify FM3 X360 D3DRS byte offsets + 0-based Xenos -> 1-based D3D9 enum conversion:
  //   40=ZENABLE, 44=ZFUNC (kGreaterEqual=6 -> 7), 48=ZWRITE, 56=CULLMODE (0->1 NONE, 2->2 CW),
  //   60=BLEND, 72/76=SRC/DST, 80=BLENDOP (kRevSubtract=4 -> 3), 96=ALPHATEST, 100=ALPHAREF,
  //   104=ALPHAFUNC (kGreater=4 -> 5). 208/308 MUST NOT clobber cull_mode or blend_op.
  rec.SetRenderState(false, 40u, 1u);
  rec.SetRenderState(false, 44u, 6u);   // Xenos kGreaterEqual -> D3D9 7
  rec.SetRenderState(false, 48u, 1u);
  rec.SetRenderState(false, 56u, 0u);   // Xenos CULL_NONE -> 1
  rec.SetRenderState(false, 208u, 6u);  // NC: non-cull offset must NOT clobber cull_mode
  rec.SetRenderState(false, 60u, 1u);   // ALPHABLENDENABLE
  rec.SetRenderState(false, 72u, 6u);   // SRCALPHA
  rec.SetRenderState(false, 76u, 7u);   // INVSRCALPHA
  rec.SetRenderState(false, 80u, 4u);   // Xenos kRevSubtract -> D3D9 3
  rec.SetRenderState(false, 308u, 1u);  // NC: non-blendop offset must NOT clobber blend_op
  rec.SetRenderState(false, 96u, 1u);   // ALPHATESTENABLE
  rec.SetRenderState(false, 100u, 128u);  // ALPHAREF
  rec.SetRenderState(false, 104u, 4u);  // Xenos kGreater -> D3D9 5

  std::vector<uint8_t> vb(3u * 32u, 0u);
  rec.DrawPrimitiveWithGeometry(false, 4u, 0u, 1u, 3u, vb);

  // Mid-pass ClearZBuffer(clear_stencil=1) -> exact 16B SHIFT_UI4_CMD_CLEAR_DEPTH_OP record.
  rec.ClearDepth(false, 0.0f, true, 0u);
  rec.DrawPrimitiveWithGeometry(false, 4u, 0u, 1u, 3u, vb);
  rec.EndRender(false, 0u);

  const auto stream = rec.BuildCommandStream(0u);
  std::vector<ShiftUi4CmdOpcode> ops;
  CHECK(Ui4CommandRecorder::ParseBinaryStreamOpcodes(stream, ops));
  CHECK(ops.size() == 5u);
  CHECK(ops[0] == SHIFT_UI4_CMD_BEGIN_PASS);
  CHECK(ops[1] == SHIFT_UI4_CMD_DRAW_FF_MESH);
  CHECK(ops[2] == SHIFT_UI4_CMD_CLEAR_DEPTH_OP);
  CHECK(ops[3] == SHIFT_UI4_CMD_DRAW_FF_MESH);
  CHECK(ops[4] == SHIFT_UI4_CMD_END_PASS);
  CHECK(rec.diagnostics().clear_depth_cmds == 1u);
  CHECK(rec.diagnostics().z_enable_draws == 2u);

  // Inspect exact packed bytes of DRAW_FF_MESH render_state & CLEAR_DEPTH 16B wire record.
  uint32_t off = 0u;
  bool checked_mesh = false;
  bool checked_clear = false;
  while (off < stream.command_bytes_size) {
    ShiftUi4CmdHeader hdr{};
    std::memcpy(&hdr, stream.command_bytes + off, sizeof(hdr));
    if (hdr.opcode == static_cast<uint32_t>(SHIFT_UI4_CMD_DRAW_FF_MESH) && !checked_mesh) {
      ShiftUi4CmdDrawFfMesh dm{};
      std::memcpy(&dm, stream.command_bytes + off, sizeof(dm));
      CHECK(dm.rs.z_enable == 1u && dm.rs.z_write_enable == 1u && dm.rs.z_func == 7u);
      CHECK(dm.rs.cull_mode == 1u);
      CHECK(dm.rs.alpha_blend_enable == 1u && dm.rs.src_blend == 6u && dm.rs.dst_blend == 7u);
      CHECK(dm.rs.blend_op == 3u);
      CHECK(dm.rs.alpha_test_enable == 1u && dm.rs.alpha_ref == 128u && dm.rs.alpha_func == 5u);
      checked_mesh = true;
    } else if (hdr.opcode == static_cast<uint32_t>(SHIFT_UI4_CMD_CLEAR_DEPTH_OP)) {
      CHECK(hdr.total_bytes == 16u);
      CobaltUi4CmdClearDepthWire cd{};
      std::memcpy(&cd, stream.command_bytes + off, sizeof(cd));
      CHECK(cd.depth_value == 0.0f && cd.clear_stencil == 1u && cd.stencil_value == 0u);
      CHECK(cd.pad[0] == 0u && cd.pad[1] == 0u);
      checked_clear = true;
    }
    off += hdr.total_bytes;
  }
  CHECK(checked_mesh && checked_clear);

  // JSON export contains CLEAR_DEPTH and alpha_func.
  const std::string json = rec.ExportFrameJson();
  CHECK(json.find("\"CLEAR_DEPTH\"") != std::string::npos);
  CHECK(json.find("\"alpha_func\":5") != std::string::npos);

  // NC: invalid opcode (11 = host-only OFFSCREEN_RTT) must be rejected by binary parser.
  std::vector<uint8_t> bad_bytes(sizeof(CobaltUi4CmdClearDepthWire), 0u);
  ShiftUi4CmdHeader bad_hdr{11u, 16u};
  std::memcpy(bad_bytes.data(), &bad_hdr, sizeof(bad_hdr));
  ShiftUi4FixedFuncCommandStream bad_stream{SHIFT_UI4_COMMAND_STREAM_ABI_VERSION, 1u, 1280u, 720u,
                                            0u, {0, 0, 0}, 1u, bad_bytes.data(), 16u};
  CHECK(!Ui4CommandRecorder::ParseBinaryStreamOpcodes(bad_stream, ops));
}

void TestFm3BeginRenderSeedsGridDumpDefaults() {
  Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
  rec.ResetFrame(88u, 1280u, 720u);
  rec.BeginRender(false, 0u, 0u, 0u, 0u, 0u, 0u);
  SeedFm3FixedFuncPassDefaults(rec, false);
  std::vector<uint8_t> vb(3u * 32u, 0u);
  rec.DrawPrimitiveWithGeometry(false, 4u, 0u, 1u, 3u, vb);
  rec.EndRender(false, 0u);

  CHECK(rec.diagnostics().z_enable_draws == 1u);
  const auto stream = rec.BuildCommandStream(0u);
  CHECK(stream.command_count == 3u);
  ShiftUi4CmdDrawFfMesh dm{};
  std::memcpy(&dm, stream.command_bytes + sizeof(ShiftUi4CmdBeginPass), sizeof(dm));
  // Matches live FM3 retail grid.fh1dump #1872..#1939: Z=on/wr(greater), alphaTest=on(greater,0),
  // blend=0x010B0706(op=0 -> D3D9 1), cull=back (CW=2).
  CHECK(dm.rs.z_enable == 1u && dm.rs.z_write_enable == 1u && dm.rs.z_func == 5u);
  CHECK(dm.rs.alpha_test_enable == 1u && dm.rs.alpha_ref == 0u && dm.rs.alpha_func == 5u);
  CHECK(dm.rs.alpha_blend_enable == 1u && dm.rs.src_blend == 6u && dm.rs.dst_blend == 7u);
  CHECK(dm.rs.blend_op == 1u && dm.rs.cull_mode == 2u);
}

}  // namespace

int main() {
  TestFm3WireFormatAndDigitalGaugeRtt();
  TestFm3PixelSnapAndDecoders();
  TestFm3CMeshVbIbDecodingAndWire();
  TestLinearMaterialAndNativeElideContract();
  TestFm3OverlayCaptureTransformAndCmdBufReplay();
  TestNegativeControls();
  TestRenderThreadDigitalGaugeRttAndViewportIsolation();
  TestUi4StreamLatchDt0AndNegativeControls();
  TestAtomicUi4PassAndCommandGroupCommit();
  TestClearZBufferOpcodeAndAlphaFuncRoundTrip();
  TestFm3BeginRenderSeedsGridDumpDefaults();
  std::printf("fm3_ui4_bridge_tests: ALL PASS\n");
  return 0;
}
