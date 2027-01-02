#include "native_renderer/ui4_bridge/ui4_command_recorder.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace cobalt::native_renderer::ui4_bridge {

namespace {

const char* OpcodeToName(ShiftUi4CmdOpcode op) noexcept {
  if (static_cast<uint32_t>(op) == static_cast<uint32_t>(SHIFT_UI4_CMD_OFFSCREEN_RTT)) {
    return "OFFSCREEN_RTT";
  }
  if (static_cast<uint32_t>(op) == static_cast<uint32_t>(SHIFT_UI4_CMD_CLEAR_DEPTH_OP)) {
    return "CLEAR_DEPTH";
  }
  switch (op) {
    case SHIFT_UI4_CMD_BEGIN_PASS: return "BEGIN_PASS";
    case SHIFT_UI4_CMD_END_PASS: return "END_PASS";
    case SHIFT_UI4_CMD_DRAW_FF_MESH: return "DRAW_FF_MESH";
    case SHIFT_UI4_CMD_DRAW_TEXT: return "DRAW_TEXT";
    case SHIFT_UI4_CMD_DRAW_OVERLAY: return "DRAW_OVERLAY";
    case SHIFT_UI4_CMD_CUSTOM_MAP: return "CUSTOM_MAP";
    case SHIFT_UI4_CMD_CUSTOM_MOVIE: return "CUSTOM_MOVIE";
    case SHIFT_UI4_CMD_CUSTOM_PRESENT: return "CUSTOM_PRESENT";
    case SHIFT_UI4_CMD_UPLOAD_RGBA_TEX: return "UPLOAD_RGBA_TEX";
  }
  return "UNKNOWN";
}

void AppendJsonEscaped(std::ostringstream& os, const std::string& s) {
  os << '"';
  for (unsigned char c : s) {
    switch (c) {
      case '"': os << "\\\""; break;
      case '\\': os << "\\\\"; break;
      case '\n': os << "\\n"; break;
      case '\r': os << "\\r"; break;
      case '\t': os << "\\t"; break;
      default:
        if (c < 0x20u) {
          os << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c)
             << std::dec;
        } else {
          os << static_cast<char>(c);
        }
        break;
    }
  }
  os << '"';
}

void AppendFloatArray(std::ostringstream& os, const float* vals, size_t n) {
  os << '[';
  for (size_t i = 0; i < n; ++i) {
    if (i > 0) os << ',';
    os << std::setprecision(6) << vals[i];
  }
  os << ']';
}

void AppendRenderStateJson(std::ostringstream& os, const ShiftUi4RenderState& rs) {
  os << "{\"alpha_blend_enable\":" << int(rs.alpha_blend_enable)
     << ",\"src_blend\":" << int(rs.src_blend)
     << ",\"dst_blend\":" << int(rs.dst_blend)
     << ",\"blend_op\":" << int(rs.blend_op)
     << ",\"alpha_test_enable\":" << int(rs.alpha_test_enable)
     << ",\"alpha_func\":" << int(rs.alpha_func)
     << ",\"alpha_ref\":" << int(rs.alpha_ref)
     << ",\"cull_mode\":" << int(rs.cull_mode)
     << ",\"z_enable\":" << int(rs.z_enable)
     << ",\"z_write_enable\":" << int(rs.z_write_enable)
     << ",\"z_func\":" << int(rs.z_func)
     << ",\"scissor_enable\":" << int(rs.scissor_enable)
     << ",\"scissor_rect\":[" << rs.scissor_rect[0] << ',' << rs.scissor_rect[1] << ','
     << rs.scissor_rect[2] << ',' << rs.scissor_rect[3] << ']'
     << ",\"stencil_enable\":" << int(rs.stencil_enable)
     << ",\"stencil_func\":" << int(rs.stencil_func)
     << ",\"stencil_ref\":" << int(rs.stencil_ref)
     << ",\"stencil_pass\":" << int(rs.stencil_pass)
     << ",\"viewport\":";
  AppendFloatArray(os, rs.viewport, 6);
  os << '}';
}

void AppendTexRefJson(std::ostringstream& os, const RegisteredUi4Texture& t) {
  os << "{\"kind\":" << int(t.kind)
     << ",\"stable_id\":" << t.guest_key
     << ",\"vfs_path\":";
  AppendJsonEscaped(os, t.vfs_path);
  os << ",\"is_srgb\":" << (t.is_srgb ? 1 : 0)
     << ",\"width\":" << t.width
     << ",\"height\":" << t.height << '}';
}

void AppendBytes(std::vector<uint8_t>& out, const void* data, size_t n) {
  if (n == 0 || data == nullptr) return;
  const auto* p = static_cast<const uint8_t*>(data);
  out.insert(out.end(), p, p + n);
}

void AppendZeroPadTo4(std::vector<uint8_t>& out) {
  while ((out.size() & 3u) != 0u) out.push_back(0u);
}

uint32_t OverlayPrimTypeToWire(const std::string& name) noexcept {
  if (name == "line") return 0u;
  if (name == "quad") return 1u;
  if (name == "circle") return 2u;
  if (name == "rounded_line") return 3u;
  if (name == "line_strip") return 4u;
  return 1u;
}

std::vector<uint16_t> Utf8ToUtf16LeFallback(const std::string& utf8) {
  std::vector<uint16_t> out;
  out.reserve(utf8.size());
  size_t i = 0;
  while (i < utf8.size()) {
    const uint8_t c = static_cast<uint8_t>(utf8[i]);
    if (c < 0x80u) {
      out.push_back(static_cast<uint16_t>(c));
      ++i;
    } else if ((c & 0xE0u) == 0xC0u && i + 1 < utf8.size()) {
      const uint16_t cp = static_cast<uint16_t>(((c & 0x1Fu) << 6) | (static_cast<uint8_t>(utf8[i + 1]) & 0x3Fu));
      out.push_back(cp);
      i += 2;
    } else if ((c & 0xF0u) == 0xE0u && i + 2 < utf8.size()) {
      const uint16_t cp = static_cast<uint16_t>(((c & 0x0Fu) << 12) |
                                                ((static_cast<uint8_t>(utf8[i + 1]) & 0x3Fu) << 6) |
                                                (static_cast<uint8_t>(utf8[i + 2]) & 0x3Fu));
      out.push_back(cp);
      i += 3;
    } else {
      ++i;
    }
  }
  return out;
}

}  // namespace

Ui4CommandRecorder::BankState::BankState() {
  for (int i = 0; i < 4; ++i) {
    material.ambient[i] = 1.0f;
    material.diffuse[i] = 1.0f;
    material.emissive[i] = 0.0f;
    material.specular[i] = 0.0f;
  }
  material.specular_power = 1.0f;
  material.opacity = 1.0f;
  material.blur_step[0] = 0.0f;
  material.blur_step[1] = 0.0f;
  material.specular_enabled = 0;
  rs.alpha_blend_enable = 1;
  rs.src_blend = 6;  // X360 D3DBLEND_SRCALPHA (NOT PC 5 = X360 INVSRCCOLOR!)
  rs.dst_blend = 7;  // X360 D3DBLEND_INVSRCALPHA (NOT PC 6 = X360 SRCALPHA!)
  rs.blend_op = 1;   // D3DBLENDOP_ADD
  rs.cull_mode = 2;  // X360 D3DCULL_CW (culls unlit CW back-faces on 18v/48i UI4 panes)
  rs.z_func = 4;     // LESSEQUAL
  rs.viewport[0] = 0.0f;
  rs.viewport[1] = 0.0f;
  rs.viewport[2] = 1280.0f;
  rs.viewport[3] = 720.0f;
  rs.viewport[4] = 0.0f;
  rs.viewport[5] = 1.0f;
}

Ui4CommandRecorder::Ui4CommandRecorder(Ui4TextureRegistry* texture_registry)
    : textures_(texture_registry) {}

void Ui4CommandRecorder::ResetFrame(uint32_t frame_index, uint32_t canvas_w, uint32_t canvas_h) {
  std::lock_guard<std::mutex> lock(mutex_);
  frame_index_ = frame_index;
  canvas_w_ = canvas_w;
  canvas_h_ = canvas_h;
  frame_commands_.clear();
  packed_binary_.clear();
  // Never carry unbalanced immediate-pass staging across frame boundaries (prevents 2x/3x stacking).
  imm_staging_commands_.clear();
  imm_pass_depth_ = 0u;
}

void Ui4CommandRecorder::EmitCommand(bool is_cmd, RecordedUi4Command cmd) {
  if (is_cmd) {
    if (!is_recording_cmd_group_) return;
    cmd_staging_ring_[record_index_ % SHIFT_UI4_CMD_GROUP_RING_SIZE].push_back(std::move(cmd));
  } else if (imm_pass_depth_ > 0u) {
    imm_staging_commands_.push_back(std::move(cmd));
  } else {
    frame_commands_.push_back(std::move(cmd));
  }
}

void Ui4CommandRecorder::BeginRender(bool is_cmd, uint32_t rt_mode, uint32_t clear_argb,
                                     uint64_t rt_target_id, uint32_t rt_width, uint32_t rt_height,
                                     uint32_t clear_flags) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_BEGIN_PASS;
  cmd.pass_rt_mode = rt_mode;
  cmd.pass_clear_argb = clear_argb;
  cmd.pass_clear_flags = clear_flags;
  cmd.pass_rt_target_id = rt_target_id;
  cmd.pass_rt_width = rt_width;
  cmd.pass_rt_height = rt_height;
  if (!is_cmd) {
    ++imm_pass_depth_;
  }
  EmitCommand(is_cmd, std::move(cmd));
}

bool Ui4CommandRecorder::PromoteActivePassToDigitalGaugeRtt(uint64_t rt_target_id,
                                                            uint32_t rt_width,
                                                            uint32_t rt_height,
                                                            uint32_t clear_argb,
                                                            uint32_t clear_flags,
                                                            const std::string& label) {
  if (rt_target_id == 0u || rt_width == 0u || rt_height == 0u) return false;
  std::lock_guard<std::mutex> lock(mutex_);
  auto& active_vec = (imm_pass_depth_ > 0u) ? imm_staging_commands_ : frame_commands_;
  if (active_vec.empty()) return false;
  auto& last = active_vec.back();
  if (last.opcode != SHIFT_UI4_CMD_BEGIN_PASS || last.pass_rt_target_id != 0u) {
    return false;
  }
  last.pass_rt_mode = 1u;
  last.pass_rt_target_id = rt_target_id;
  last.pass_rt_width = rt_width;
  last.pass_rt_height = rt_height;
  last.pass_clear_argb = clear_argb;
  last.pass_clear_flags = clear_flags;

  RecordedUi4Command rtt_marker{};
  rtt_marker.opcode = SHIFT_UI4_CMD_OFFSCREEN_RTT;
  rtt_marker.custom.opcode = SHIFT_UI4_CMD_OFFSCREEN_RTT;
  rtt_marker.custom.mode_or_track = 1u;
  rtt_marker.custom.handle = rt_target_id;
  rtt_marker.custom.label = label;
  active_vec.insert(active_vec.end() - 1, std::move(rtt_marker));
  return true;
}

void Ui4CommandRecorder::EndRender(bool is_cmd, uint64_t rt_target_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_END_PASS;
  cmd.pass_rt_target_id = rt_target_id;
  if (is_cmd) {
    EmitCommand(true, std::move(cmd));
    return;
  }
  EmitCommand(false, std::move(cmd));
  if (imm_pass_depth_ > 0u) {
    --imm_pass_depth_;
    if (imm_pass_depth_ == 0u && !imm_staging_commands_.empty()) {
      frame_commands_.insert(frame_commands_.end(),
                             std::make_move_iterator(imm_staging_commands_.begin()),
                             std::make_move_iterator(imm_staging_commands_.end()));
      imm_staging_commands_.clear();
    }
  }
}

void Ui4CommandRecorder::ClearDepth(bool is_cmd, float depth_value, bool clear_stencil,
                                    uint8_t stencil_value) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_CLEAR_DEPTH_OP;
  cmd.clear_depth_value = depth_value;
  cmd.clear_depth_stencil = clear_stencil ? 1u : 0u;
  cmd.clear_depth_stencil_value = stencil_value;
  ++diag_.clear_depth_cmds;
  EmitCommand(is_cmd, std::move(cmd));
}

void Ui4CommandRecorder::BeginCommandGroup(uint32_t rt_mode) {
  std::lock_guard<std::mutex> lock(mutex_);
  const uint32_t idx = record_index_ % SHIFT_UI4_CMD_GROUP_RING_SIZE;
  auto& slot = cmd_staging_ring_[idx];
  slot.clear();
  is_recording_cmd_group_ = true;
  cmd_slot_recording_[idx] = true;
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_BEGIN_PASS;
  cmd.pass_rt_mode = rt_mode;
  slot.push_back(std::move(cmd));
}

void Ui4CommandRecorder::EndCommandGroup() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!is_recording_cmd_group_) return;
  const uint32_t idx = record_index_ % SHIFT_UI4_CMD_GROUP_RING_SIZE;
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_END_PASS;
  cmd_staging_ring_[idx].push_back(std::move(cmd));
  // Atomically publish the completed command group without disturbing in-flight readers.
  cmd_committed_ring_[idx].swap(cmd_staging_ring_[idx]);
  cmd_staging_ring_[idx].clear();
  cmd_slot_recording_[idx] = false;
  is_recording_cmd_group_ = false;
  record_index_ = (record_index_ + 1u) % SHIFT_UI4_CMD_GROUP_RING_SIZE;
}

void Ui4CommandRecorder::PlayCommandGroup() {
  std::lock_guard<std::mutex> lock(mutex_);
  const uint32_t idx = play_index_ % SHIFT_UI4_CMD_GROUP_RING_SIZE;
  if (cmd_slot_recording_[idx]) {
    ++diag_.torn_group_avoided;
  }
  auto& slot = cmd_committed_ring_[idx];
  for (const auto& cmd : slot) {
    if (cmd.opcode == SHIFT_UI4_CMD_DRAW_FF_MESH || cmd.opcode == SHIFT_UI4_CMD_DRAW_TEXT) {
      ++diag_.cmd_group_replayed_draws;
    }
    EmitCommand(false, cmd);
  }
  // Consume-on-playback prevents catch-up frames from replaying stale slots (2x/3x stacking).
  slot.clear();
  play_index_ = (play_index_ + 1u) % SHIFT_UI4_CMD_GROUP_RING_SIZE;
}

void Ui4CommandRecorder::SetViewport(bool is_cmd, float x, float y, float w, float h,
                                     float min_z, float max_z) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto& rs = Bank(is_cmd).rs;
  rs.viewport[0] = x; rs.viewport[1] = y;
  rs.viewport[2] = w; rs.viewport[3] = h;
  rs.viewport[4] = min_z; rs.viewport[5] = max_z;
}

void Ui4CommandRecorder::SetScissor(bool is_cmd, bool enable, int32_t x, int32_t y,
                                    int32_t w, int32_t h) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto& rs = Bank(is_cmd).rs;
  rs.scissor_enable = enable ? 1u : 0u;
  rs.scissor_rect[0] = x; rs.scissor_rect[1] = y;
  rs.scissor_rect[2] = w; rs.scissor_rect[3] = h;
}

void Ui4CommandRecorder::SetRenderState(bool is_cmd, uint32_t d3d_state, uint32_t value) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto& rs = Bank(is_cmd).rs;
  // Xbox 360 D3DRS byte offsets verified directly from FM3 UC v0.0.0.8 call sites
  // (sub_827AC670, sub_8270C3B0, sub_827A9EC0, sub_827DD0D0, sub_82881880, sub_8276B938)
  // and live grid.fh1dump #1860..#1939:
  //   40=ZENABLE, 44=ZFUNC (0-based Xenos CompareFunction), 48=ZWRITEENABLE,
  //   56=CULLMODE (0=NONE, 2=CW/back, 6=CCW/front), 60=ALPHABLENDENABLE,
  //   72=SRCBLEND, 76=DESTBLEND, 80=BLENDOP (0-based Xenos BlendOp),
  //   96=ALPHATESTENABLE, 100=ALPHAREF, 104=ALPHAFUNC (0-based Xenos CompareFunction),
  //   108=STENCILENABLE, 360=SCISSORTESTENABLE.
  // Note: 64/84/88 are separate-alpha blend states; 208 and 308 are NOT cull/blend_op.
  // shift-engine map_d3d_cmp / map_d3d_blend_op / alpha_test_vec expect 1-based PC D3D9 enums.
  auto xenos_cmp_to_d3d9 = [](uint32_t v) noexcept -> uint8_t {
    return static_cast<uint8_t>((v & 7u) + 1u);  // 0..7 -> 1..8 (kGreater 4 -> 5)
  };
  auto xenos_blend_op_to_d3d9 = [](uint32_t v) noexcept -> uint8_t {
    switch (v) {
      case 0u: return 1u;  // kAdd -> D3DBLENDOP_ADD
      case 1u: return 2u;  // kSubtract -> D3DBLENDOP_SUBTRACT
      case 2u: return 4u;  // kMin -> D3DBLENDOP_MIN
      case 3u: return 5u;  // kMax -> D3DBLENDOP_MAX
      case 4u: return 3u;  // kRevSubtract -> D3DBLENDOP_REVSUBTRACT
      default: return 1u;
    }
  };
  switch (d3d_state) {
    case 40u:  rs.z_enable = static_cast<uint8_t>(value != 0); break;
    case 44u:  rs.z_func = xenos_cmp_to_d3d9(value); break;
    case 48u:  rs.z_write_enable = static_cast<uint8_t>(value != 0); break;
    case 56u:  rs.cull_mode = (value == 0u) ? 1u : static_cast<uint8_t>(value & 0xFFu); break;
    case 60u:  rs.alpha_blend_enable = static_cast<uint8_t>(value != 0); break;
    case 72u:  rs.src_blend = static_cast<uint8_t>(value & 0xFFu); break;
    case 76u:  rs.dst_blend = static_cast<uint8_t>(value & 0xFFu); break;
    case 80u:  rs.blend_op = xenos_blend_op_to_d3d9(value); break;
    case 96u:  rs.alpha_test_enable = static_cast<uint8_t>(value != 0); break;
    case 100u: rs.alpha_ref = static_cast<uint8_t>(value & 0xFFu); break;
    case 104u: rs.alpha_func = xenos_cmp_to_d3d9(value); break;
    case 108u: rs.stencil_enable = static_cast<uint8_t>(value != 0); break;
    case 360u: rs.scissor_enable = static_cast<uint8_t>(value != 0); break;
    default: break;
  }
}

void Ui4CommandRecorder::SetSamplerState(bool is_cmd, uint32_t stage, uint32_t sampler_state,
                                         uint32_t value) {
  if (stage >= SHIFT_UI4_MAX_TEX_STAGES) return;
  std::lock_guard<std::mutex> lock(mutex_);
  auto& st = Bank(is_cmd).stages[stage];
  auto map_x360_addr = [](uint32_t v) noexcept -> uint8_t {
    // X360 D3DTADDRESS: 0=WRAP, 1=MIRROR, 2=CLAMP, 6=BORDER (-> shader mode 3).
    if (v == 6u || v == 4u || v == 5u || v == 7u) return 3u;
    if (v == 0u || v == 1u || v == 2u) return static_cast<uint8_t>(v);
    return 2u;  // CLAMP
  };
  switch (sampler_state) {
    case 0u:  st.addr_u = map_x360_addr(value); break;
    case 4u:  st.addr_v = map_x360_addr(value); break;
    case 12u: st.border_argb = value; break;
    case 16u: st.filter_mag = static_cast<uint8_t>(value & 0xFFu); break;
    case 20u: st.filter_min = static_cast<uint8_t>(value & 0xFFu); break;
    default: break;
  }
}

void Ui4CommandRecorder::SetTextureAlphaBlendData(bool is_cmd, uint32_t blend_en, uint32_t src_b,
                                                  uint32_t dst_b, uint32_t blend_op) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto& rs = Bank(is_cmd).rs;
  rs.alpha_blend_enable = static_cast<uint8_t>(blend_en != 0);
  rs.src_blend = static_cast<uint8_t>(src_b & 0xFFu);
  rs.dst_blend = static_cast<uint8_t>(dst_b & 0xFFu);
  rs.blend_op = static_cast<uint8_t>(blend_op & 0xFFu);
}

void Ui4CommandRecorder::SetWorldTransform(bool is_cmd, const float m[16]) {
  std::lock_guard<std::mutex> lock(mutex_);
  std::memcpy(Bank(is_cmd).world, m, sizeof(float) * 16);
}

void Ui4CommandRecorder::SetViewTransform(bool is_cmd, const float m[16]) {
  std::lock_guard<std::mutex> lock(mutex_);
  std::memcpy(Bank(is_cmd).view, m, sizeof(float) * 16);
}

void Ui4CommandRecorder::SetProjTransform(bool is_cmd, const float m[16]) {
  std::lock_guard<std::mutex> lock(mutex_);
  std::memcpy(Bank(is_cmd).proj, m, sizeof(float) * 16);
}

void Ui4CommandRecorder::SetMaterial(bool is_cmd, const float ambient[4], const float diffuse[4],
                                     const float emissive[4], const float specular[4],
                                     float spec_power, float opacity, const float blur_step[2],
                                     bool spec_enabled, bool bypass_srgb_decode) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto& mat = Bank(is_cmd).material;
  SrgbToLinearRgba(ambient, mat.ambient, bypass_srgb_decode);
  SrgbToLinearRgba(diffuse, mat.diffuse, bypass_srgb_decode);
  SrgbToLinearRgba(emissive, mat.emissive, bypass_srgb_decode);
  SrgbToLinearRgba(specular, mat.specular, bypass_srgb_decode);
  mat.specular_power = spec_power;
  mat.opacity = opacity;
  mat.blur_step[0] = blur_step[0];
  mat.blur_step[1] = blur_step[1];
  mat.specular_enabled = spec_enabled ? 1u : 0u;
  // Always 1: SrgbToLinearRgba already outputs linear (or FM3 linear passthrough),
  // preventing double sRGB->linear material linearization in ShiftFixedFuncUiExecutor (#482/#484).
  mat.is_linear_input = 1u;
}

void Ui4CommandRecorder::ResetLights(bool is_cmd) {
  std::lock_guard<std::mutex> lock(mutex_);
  Bank(is_cmd).light_count = 0;
}

void Ui4CommandRecorder::AddLight(bool is_cmd, uint32_t light_type, const float diffuse[4],
                                  const float specular[4], const float ambient[4],
                                  const float pos[3], const float dir[3], float falloff,
                                  const float atten[3], float theta, float phi,
                                  bool bypass_srgb_decode) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto& bank = Bank(is_cmd);
  if (bank.light_count >= SHIFT_UI4_MAX_LIGHTS) return;
  auto& l = bank.lights[bank.light_count];
  l.position[0] = pos[0]; l.position[1] = pos[1]; l.position[2] = pos[2]; l.position[3] = 1.0f;
  const float nx = -dir[0], ny = -dir[1], nz = -dir[2];
  const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
  const float inv = (len > 1e-8f) ? (1.0f / len) : 0.0f;
  l.neg_dir_is_dir[0] = nx * inv;
  l.neg_dir_is_dir[1] = ny * inv;
  l.neg_dir_is_dir[2] = nz * inv;
  l.neg_dir_is_dir[3] = (light_type == 3u) ? 1.0f : 0.0f;
  SrgbToLinearRgba(ambient, l.ambient, bypass_srgb_decode);
  SrgbToLinearRgba(diffuse, l.diffuse, bypass_srgb_decode);
  SrgbToLinearRgba(specular, l.specular, bypass_srgb_decode);
  l.attenuation[0] = atten[0]; l.attenuation[1] = atten[1];
  l.attenuation[2] = atten[2]; l.attenuation[3] = 1.0f;
  const float c_phi = std::cos(phi * 0.5f);
  const float c_theta = std::cos(theta * 0.5f);
  const float denom = c_theta - c_phi;
  l.spot_flags[0] = (denom != 0.0f) ? (c_phi / denom) : 1.0f;
  l.spot_flags[1] = falloff;
  l.spot_flags[2] = (light_type == 1u) ? 1.0f : 0.0f;
  l.spot_flags[3] = (light_type == 2u) ? 1.0f : 0.0f;
  ++bank.light_count;
}

void Ui4CommandRecorder::SetTexture(bool is_cmd, uint32_t stage, uint64_t guest_tex_key,
                                    bool resource_ready) {
  if (stage >= SHIFT_UI4_MAX_TEX_STAGES) return;
  std::lock_guard<std::mutex> lock(mutex_);
  auto& st = Bank(is_cmd).stages[stage];
  if (!resource_ready || guest_tex_key == 0) {
    // Matches retail CFixedFunctionRendererX360::SetTexture: disables color & alpha ops.
    st.tex = RegisteredUi4Texture{};
    st.color_enabled = ResolveColorTextureStageOp(0u, st.color_stage);
    st.alpha_enabled = ResolveAlphaTextureStageOp(0u, 0u, st.alpha_stage);
    return;
  }
  RegisteredUi4Texture resolved{};
  if (textures_ != nullptr && textures_->Resolve(guest_tex_key, resolved)) {
    st.tex = std::move(resolved);
  } else {
    // Explicit unresolved tracking â€” zero silent texture substitution.
    ++diag_.unresolved_textures;
    st.tex = RegisteredUi4Texture{};
    st.tex.guest_key = guest_tex_key;
    st.tex.kind = SHIFT_UI4_TEX_NONE;
  }
}

void Ui4CommandRecorder::ClearTexture(bool is_cmd, uint32_t stage) {
  SetTexture(is_cmd, stage, 0, false);
}

void Ui4CommandRecorder::ClearTextures(bool is_cmd) {
  for (uint32_t s = 0; s < SHIFT_UI4_MAX_TEX_STAGES; ++s) {
    ClearTexture(is_cmd, s);
  }
}

void Ui4CommandRecorder::SetTextureColorOp(bool is_cmd, uint32_t stage, uint32_t op,
                                           uint32_t /*arg1*/, uint32_t /*arg2*/) {
  if (stage >= SHIFT_UI4_MAX_TEX_STAGES) return;
  std::lock_guard<std::mutex> lock(mutex_);
  auto& st = Bank(is_cmd).stages[stage];
  st.color_enabled = ResolveColorTextureStageOp(op, st.color_stage);
}

void Ui4CommandRecorder::SetTextureAlphaOp(bool is_cmd, uint32_t stage, uint32_t op,
                                           uint32_t /*arg1*/, uint32_t arg2) {
  if (stage >= SHIFT_UI4_MAX_TEX_STAGES) return;
  std::lock_guard<std::mutex> lock(mutex_);
  auto& st = Bank(is_cmd).stages[stage];
  st.alpha_enabled = ResolveAlphaTextureStageOp(op, arg2, st.alpha_stage);
}

void Ui4CommandRecorder::SetTextureSaturation(bool is_cmd, uint32_t stage, float sat) {
  if (stage >= SHIFT_UI4_MAX_TEX_STAGES) return;
  std::lock_guard<std::mutex> lock(mutex_);
  Bank(is_cmd).stages[stage].saturation = sat;
}

void Ui4CommandRecorder::SetTextureTransform(bool is_cmd, uint32_t stage, const float m[16]) {
  if (stage >= SHIFT_UI4_MAX_TEX_STAGES) return;
  std::lock_guard<std::mutex> lock(mutex_);
  std::memcpy(Bank(is_cmd).stages[stage].uv_transform, m, sizeof(float) * 16);
}

void Ui4CommandRecorder::SetStreamSource(bool is_cmd, uint64_t vb_id, uint32_t stride) {
  std::lock_guard<std::mutex> lock(mutex_);
  Bank(is_cmd).vb_id = vb_id;
  Bank(is_cmd).vb_stride = stride;
}

void Ui4CommandRecorder::SetIndices(bool is_cmd, uint64_t ib_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  Bank(is_cmd).ib_id = ib_id;
}

uint32_t Ui4CommandRecorder::ActiveStageCount(const BankState& b) const noexcept {
  for (int s = static_cast<int>(SHIFT_UI4_MAX_TEX_STAGES) - 1; s >= 0; --s) {
    if (b.stages[s].color_enabled || b.stages[s].alpha_enabled) {
      return static_cast<uint32_t>(s + 1);
    }
  }
  return 0u;
}

void Ui4CommandRecorder::DrawIndexedPrimitive(bool is_cmd, uint32_t prim_type, uint32_t base_vtx,
                                              uint32_t start_idx, uint32_t prim_count) {
  DrawIndexedPrimitiveWithGeometry(is_cmd, prim_type, base_vtx, start_idx, prim_count,
                                   0u, {}, 0u, false, {});
}

void Ui4CommandRecorder::DrawIndexedPrimitiveWithGeometry(
    bool is_cmd, uint32_t prim_type, uint32_t base_vtx, uint32_t start_idx, uint32_t prim_count,
    uint32_t vertex_count, std::vector<uint8_t> vertex_bytes, uint32_t index_count, bool index32,
    std::vector<uint8_t> index_bytes) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto& b = Bank(is_cmd);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_DRAW_FF_MESH;
  auto& d = cmd.ff_mesh;
  std::memcpy(d.world, b.world, sizeof(d.world));
  std::memcpy(d.view, b.view, sizeof(d.view));
  std::memcpy(d.proj, b.proj, sizeof(d.proj));
  d.material = b.material;
  d.light_count = b.light_count;
  d.lights = b.lights;
  d.stage_count = ActiveStageCount(b);
  d.stages = b.stages;
  d.rs = b.rs;
  d.vb_id = b.vb_id;
  d.ib_id = b.ib_id;
  d.vb_stride = b.vb_stride;
  d.prim_type = prim_type;
  d.base_vertex = base_vtx;
  d.start_index = start_idx;
  d.prim_count = prim_count;
  d.vertex_count = vertex_count;
  d.index_count = index_count;
  d.indexed = true;
  d.index32 = index32;
  d.vertex_bytes = std::move(vertex_bytes);
  d.index_bytes = std::move(index_bytes);
  if (d.rs.z_enable != 0u) ++diag_.z_enable_draws;
  if (is_cmd) ++diag_.cmd_group_recorded_draws; else ++diag_.immediate_draws;
  EmitCommand(is_cmd, std::move(cmd));
}

void Ui4CommandRecorder::DrawPrimitive(bool is_cmd, uint32_t prim_type, uint32_t start_vtx,
                                       uint32_t prim_count) {
  DrawPrimitiveWithGeometry(is_cmd, prim_type, start_vtx, prim_count, 0u, {});
}

void Ui4CommandRecorder::DrawPrimitiveWithGeometry(bool is_cmd, uint32_t prim_type,
                                                   uint32_t start_vtx, uint32_t prim_count,
                                                   uint32_t vertex_count,
                                                   std::vector<uint8_t> vertex_bytes) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto& b = Bank(is_cmd);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_DRAW_FF_MESH;
  auto& d = cmd.ff_mesh;
  std::memcpy(d.world, b.world, sizeof(d.world));
  std::memcpy(d.view, b.view, sizeof(d.view));
  std::memcpy(d.proj, b.proj, sizeof(d.proj));
  d.material = b.material;
  d.light_count = b.light_count;
  d.lights = b.lights;
  d.stage_count = ActiveStageCount(b);
  d.stages = b.stages;
  d.rs = b.rs;
  d.vb_id = b.vb_id;
  d.ib_id = 0;
  d.vb_stride = b.vb_stride;
  d.prim_type = prim_type;
  d.base_vertex = start_vtx;
  d.start_index = 0;
  d.prim_count = prim_count;
  d.vertex_count = vertex_count;
  d.index_count = 0u;
  d.indexed = false;
  d.index32 = false;
  d.vertex_bytes = std::move(vertex_bytes);
  if (d.rs.z_enable != 0u) ++diag_.z_enable_draws;
  if (is_cmd) ++diag_.cmd_group_recorded_draws; else ++diag_.immediate_draws;
  EmitCommand(is_cmd, std::move(cmd));
}

void Ui4CommandRecorder::EmitFfMeshLocked(
    bool is_cmd, uint32_t prim_type, uint32_t base_vtx, uint32_t start_idx, uint32_t prim_count,
    uint32_t vertex_count, std::vector<uint8_t> vertex_bytes, uint32_t index_count, bool indexed,
    bool index32, std::vector<uint8_t> index_bytes, uint64_t vb_id_override,
    uint64_t ib_id_override, uint32_t stride_override) {
  const auto& b = Bank(is_cmd);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_DRAW_FF_MESH;
  auto& d = cmd.ff_mesh;
  std::memcpy(d.world, b.world, sizeof(d.world));
  std::memcpy(d.view, b.view, sizeof(d.view));
  std::memcpy(d.proj, b.proj, sizeof(d.proj));
  d.material = b.material;
  d.light_count = b.light_count;
  d.lights = b.lights;
  d.stage_count = ActiveStageCount(b);
  d.stages = b.stages;
  d.rs = b.rs;
  d.vb_id = vb_id_override != 0u ? vb_id_override : b.vb_id;
  d.ib_id = indexed ? (ib_id_override != 0u ? ib_id_override : b.ib_id) : 0u;
  d.vb_stride = stride_override != 0u ? stride_override : b.vb_stride;
  d.prim_type = prim_type;
  d.base_vertex = base_vtx;
  d.start_index = start_idx;
  d.prim_count = prim_count;
  d.vertex_count = vertex_count;
  d.index_count = indexed ? index_count : 0u;
  d.indexed = indexed;
  d.index32 = indexed ? index32 : false;
  d.vertex_bytes = std::move(vertex_bytes);
  if (indexed) d.index_bytes = std::move(index_bytes);
  if (d.rs.z_enable != 0u) ++diag_.z_enable_draws;
  if (is_cmd) ++diag_.cmd_group_recorded_draws; else ++diag_.immediate_draws;
  EmitCommand(is_cmd, std::move(cmd));
}

void Ui4CommandRecorder::DrawMesh(bool is_cmd, uint64_t mesh_id, uint32_t subset_index) {
  DrawMeshWithGeometry(is_cmd, mesh_id, 0u, subset_index, 0u, 0u, {}, 0u, false, {});
}

void Ui4CommandRecorder::DrawMeshWithGeometry(bool is_cmd, uint64_t mesh_id, uint64_t ib_id,
                                              uint32_t subset_index, uint32_t prim_count,
                                              uint32_t vertex_count,
                                              std::vector<uint8_t> vertex_bytes,
                                              uint32_t index_count, bool index32,
                                              std::vector<uint8_t> index_bytes) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (index_count > 0u) {
    EmitFfMeshLocked(is_cmd, 4u, 0u, 0u, prim_count, vertex_count, std::move(vertex_bytes),
                     index_count, true, index32, std::move(index_bytes), mesh_id, ib_id, 32u);
  } else if (vertex_count > 0u) {
    EmitFfMeshLocked(is_cmd, 4u, 0u, 0u, prim_count, vertex_count, std::move(vertex_bytes),
                     0u, false, false, {}, mesh_id, ib_id, 32u);
  } else {
    EmitFfMeshLocked(is_cmd, 4u, subset_index, 0u, prim_count, 0u, {}, 0u, true, false, {},
                     mesh_id, ib_id, 32u);
  }
}

void Ui4CommandRecorder::DrawText(bool is_cmd, const RecordedTextDraw& info) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto& b = Bank(is_cmd);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_DRAW_TEXT;
  cmd.text = info;
  std::memcpy(cmd.text.world, b.world, sizeof(b.world));
  std::memcpy(cmd.text.view, b.view, sizeof(b.view));
  std::memcpy(cmd.text.proj, b.proj, sizeof(b.proj));
  cmd.text.rs = b.rs;
  ++diag_.text_draws;
  if (is_cmd) ++diag_.cmd_group_recorded_draws; else ++diag_.immediate_draws;
  EmitCommand(is_cmd, std::move(cmd));
}

void Ui4CommandRecorder::DrawTextComplete(bool is_cmd, uint32_t predication, const float world[16],
                                          const RecordedTextDraw& info) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto& b = Bank(is_cmd);
  if (world != nullptr) {
    std::memcpy(b.world, world, sizeof(b.world));
  }
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_DRAW_TEXT;
  cmd.text = info;
  cmd.text.predication = predication;
  std::memcpy(cmd.text.world, b.world, sizeof(b.world));
  std::memcpy(cmd.text.view, b.view, sizeof(b.view));
  std::memcpy(cmd.text.proj, b.proj, sizeof(b.proj));
  cmd.text.rs = b.rs;
  ++diag_.text_draws;
  if (is_cmd) ++diag_.cmd_group_recorded_draws; else ++diag_.immediate_draws;
  EmitCommand(is_cmd, std::move(cmd));
}

void Ui4CommandRecorder::OverlayRecordBegin(uint64_t cmdbuf_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  is_recording_overlay_cmdbuf_ = true;
  active_overlay_cmdbuf_ = cmdbuf_id;
  overlay_cmdbufs_[cmdbuf_id].clear();
}

void Ui4CommandRecorder::OverlayRecordEnd(uint64_t cmdbuf_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (is_recording_overlay_cmdbuf_ && (cmdbuf_id == 0u || active_overlay_cmdbuf_ == cmdbuf_id)) {
    is_recording_overlay_cmdbuf_ = false;
  }
}

void Ui4CommandRecorder::OverlayPlayCommandBuffer(uint64_t cmdbuf_id) {
  OverlayPlayCommandBuffer(cmdbuf_id, nullptr, nullptr);
}

void Ui4CommandRecorder::OverlayPlayCommandBuffer(uint64_t cmdbuf_id,
                                                  const float* override_transform_16,
                                                  const ShiftUi4RenderState* override_rs) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = overlay_cmdbufs_.find(cmdbuf_id);
  if (it == overlay_cmdbufs_.end()) return;
  for (const auto& cmd : it->second) {
    RecordedUi4Command replayed = cmd;
    if (replayed.opcode == SHIFT_UI4_CMD_DRAW_OVERLAY) {
      if (override_transform_16 != nullptr) {
        std::memcpy(replayed.overlay.transform, override_transform_16,
                    sizeof(replayed.overlay.transform));
      }
      if (override_rs != nullptr) {
        replayed.overlay.rs = *override_rs;
      }
    }
    EmitCommand(false, std::move(replayed));
    ++diag_.overlay_draws;
  }
}

void Ui4CommandRecorder::OverlayDraw(const RecordedOverlayDraw& draw) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_DRAW_OVERLAY;
  cmd.overlay = draw;
  if (is_recording_overlay_cmdbuf_) {
    overlay_cmdbufs_[active_overlay_cmdbuf_].push_back(std::move(cmd));
  } else {
    EmitCommand(false, std::move(cmd));
    ++diag_.overlay_draws;
  }
}

void Ui4CommandRecorder::RecordCustomMap(uint64_t map_handle, const float rect[4]) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_CUSTOM_MAP;
  cmd.custom.opcode = SHIFT_UI4_CMD_CUSTOM_MAP;
  cmd.custom.handle = map_handle;
  cmd.custom.label = "CUIMapRenderer";
  std::memcpy(cmd.custom.rect, rect, sizeof(float) * 4);
  EmitCommand(false, std::move(cmd));
  ++diag_.custom_draws;
}

void Ui4CommandRecorder::RecordCustomMovie(uint64_t movie_handle, const std::string& movie_name,
                                           const float rect[4], float alpha) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_CUSTOM_MOVIE;
  cmd.custom.opcode = SHIFT_UI4_CMD_CUSTOM_MOVIE;
  cmd.custom.handle = movie_handle;
  cmd.custom.label = movie_name;
  std::memcpy(cmd.custom.rect, rect, sizeof(float) * 4);
  cmd.custom.alpha = alpha;
  EmitCommand(false, std::move(cmd));
  ++diag_.custom_draws;
}

void Ui4CommandRecorder::RecordCustomPresentation(uint64_t view_handle, const float rect[4]) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_CUSTOM_PRESENT;
  cmd.custom.opcode = SHIFT_UI4_CMD_CUSTOM_PRESENT;
  cmd.custom.handle = view_handle;
  cmd.custom.label = "CUI4PresentationRenderer";
  std::memcpy(cmd.custom.rect, rect, sizeof(float) * 4);
  EmitCommand(false, std::move(cmd));
  ++diag_.custom_draws;
}

void Ui4CommandRecorder::RecordOffscreenRtt(uint32_t track_or_kind, const std::string& rtt_name,
                                            uint64_t handle) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_OFFSCREEN_RTT;
  cmd.custom.opcode = SHIFT_UI4_CMD_OFFSCREEN_RTT;
  cmd.custom.handle = handle;
  cmd.custom.mode_or_track = track_or_kind;
  cmd.custom.label = rtt_name;
  EmitCommand(false, std::move(cmd));
  ++diag_.custom_draws;
}

ShiftUi4FixedFuncCommandStream Ui4CommandRecorder::BuildCommandStream(uint8_t projection_mode) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (imm_pass_depth_ > 0u) {
    ++diag_.torn_pass_deferred;
  }
  packed_binary_.clear();
  uint32_t emitted_count = 0u;
  for (const auto& cmd : frame_commands_) {
    const size_t rec_start = packed_binary_.size();
    if (cmd.opcode == SHIFT_UI4_CMD_BEGIN_PASS) {
      ShiftUi4CmdBeginPass bp{};
      bp.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_BEGIN_PASS);
      bp.hdr.total_bytes = static_cast<uint32_t>(sizeof(bp));
      bp.rt_target_id = cmd.pass_rt_target_id;
      bp.rt_width = (cmd.pass_rt_width > 0u) ? cmd.pass_rt_width : canvas_w_;
      bp.rt_height = (cmd.pass_rt_height > 0u) ? cmd.pass_rt_height : canvas_h_;
      bp.clear_flags = cmd.pass_clear_flags;
      bp.clear_argb = cmd.pass_clear_argb;
      bp.ortho_half_pixel_mode = projection_mode;
      bp.gamma2_encode = 0u;   // FM3 UC UI4 renders in linear/gamma space (NO sqrt gamma2 encode).
      bp.fm3_pixel_snap = 1u;  // FM3 UC VS viewportSize pixel-snap (#363).
      bp.pass_mode = static_cast<uint8_t>(cmd.pass_rt_mode & 0xFFu);
      AppendBytes(packed_binary_, &bp, sizeof(bp));
      AppendZeroPadTo4(packed_binary_);
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_END_PASS) {
      ShiftUi4CmdEndPass ep{};
      ep.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_END_PASS);
      ep.hdr.total_bytes = static_cast<uint32_t>(sizeof(ep));
      ep.rt_target_id = cmd.pass_rt_target_id;
      AppendBytes(packed_binary_, &ep, sizeof(ep));
      AppendZeroPadTo4(packed_binary_);
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_CLEAR_DEPTH_OP) {
      CobaltUi4CmdClearDepthWire cd{};
      cd.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_CLEAR_DEPTH_OP);
      cd.hdr.total_bytes = static_cast<uint32_t>(sizeof(cd));
      cd.depth_value = cmd.clear_depth_value;
      cd.clear_stencil = cmd.clear_depth_stencil;
      cd.stencil_value = cmd.clear_depth_stencil_value;
      cd.pad[0] = 0u;
      cd.pad[1] = 0u;
      AppendBytes(packed_binary_, &cd, sizeof(cd));
      AppendZeroPadTo4(packed_binary_);
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_FF_MESH) {
      const auto& m = cmd.ff_mesh;
      const uint32_t stride = (m.vb_stride >= 32u) ? m.vb_stride : 32u;
      const size_t expected_vb = static_cast<size_t>(m.vertex_count) * stride;
      if (m.vertex_count == 0u || m.vertex_bytes.size() < expected_vb) {
        continue;  // Skip draws without captured GPU vertices so executor sees 0 invalid_records.
      }
      const size_t idx_elem = m.index32 ? 4u : 2u;
      const size_t expected_ib = static_cast<size_t>(m.index_count) * idx_elem;
      const uint32_t idx_cnt = (m.index_count > 0u && m.index_bytes.size() >= expected_ib)
                                   ? m.index_count
                                   : 0u;
      const uint32_t nl = std::min<uint32_t>(m.light_count, SHIFT_UI4_MAX_LIGHTS);
      const uint32_t ns = std::min<uint32_t>(m.stage_count, SHIFT_UI4_MAX_STAGES);

      ShiftUi4CmdDrawFfMesh dm{};
      dm.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_DRAW_FF_MESH);
      std::memcpy(dm.world, m.world, sizeof(dm.world));
      std::memcpy(dm.view, m.view, sizeof(dm.view));
      std::memcpy(dm.proj, m.proj, sizeof(dm.proj));
      dm.material = m.material;
      dm.rs = m.rs;
      dm.light_count = nl;
      dm.stage_count = ns;
      dm.prim_type = m.prim_type ? m.prim_type : 4u;
      dm.base_vertex = static_cast<int32_t>(m.base_vertex);
      dm.start_index = m.start_index;
      dm.prim_count = m.prim_count;
      dm.vertex_count = m.vertex_count;
      dm.index_count = idx_cnt;
      dm.vertex_stride = stride;
      dm.flags = SHIFT_UI4_FF_FLAG_FM3_PIXEL_SNAP |
                 (m.index32 ? SHIFT_UI4_FF_FLAG_INDEX32 : 0u);
      dm.big_pane_u0 = 0.0f;

      AppendBytes(packed_binary_, &dm, sizeof(dm));
      for (uint32_t li = 0; li < nl; ++li) {
        AppendBytes(packed_binary_, &m.lights[li], sizeof(ShiftUi4FixedFuncLight));
      }
      for (uint32_t s = 0; s < ns; ++s) {
        ShiftUi4TexStageState st{};
        st.tex.stable_id = m.stages[s].tex.guest_key;
        st.tex.kind = static_cast<uint8_t>(m.stages[s].tex.kind);
        st.tex.is_srgb = m.stages[s].tex.is_srgb ? 1u : 0u;
        st.tex.width = m.stages[s].tex.width;
        st.tex.height = m.stages[s].tex.height;
        st.tex.vfs_path = nullptr;
        std::memcpy(st.uv_transform, m.stages[s].uv_transform, sizeof(st.uv_transform));
        std::memcpy(st.color_stage, m.stages[s].color_stage, sizeof(st.color_stage));
        std::memcpy(st.alpha_stage, m.stages[s].alpha_stage, sizeof(st.alpha_stage));
        st.saturation = m.stages[s].saturation;
        st.addr_u = m.stages[s].addr_u;
        st.addr_v = m.stages[s].addr_v;
        st.filter_min = m.stages[s].filter_min;
        st.filter_mag = m.stages[s].filter_mag;
        st.border_argb = m.stages[s].border_argb;
        AppendBytes(packed_binary_, &st, sizeof(st));
      }
      for (uint32_t s = 0; s < ns; ++s) {
        const uint32_t plen = static_cast<uint32_t>(m.stages[s].tex.vfs_path.size());
        AppendBytes(packed_binary_, &plen, sizeof(plen));
      }
      for (uint32_t s = 0; s < ns; ++s) {
        if (!m.stages[s].tex.vfs_path.empty()) {
          AppendBytes(packed_binary_, m.stages[s].tex.vfs_path.data(),
                      m.stages[s].tex.vfs_path.size());
        }
      }
      AppendZeroPadTo4(packed_binary_);
      AppendBytes(packed_binary_, m.vertex_bytes.data(), expected_vb);
      if (idx_cnt > 0u) {
        AppendBytes(packed_binary_, m.index_bytes.data(), static_cast<size_t>(idx_cnt) * idx_elem);
      }
      AppendZeroPadTo4(packed_binary_);
      const uint32_t total = static_cast<uint32_t>(packed_binary_.size() - rec_start);
      std::memcpy(packed_binary_.data() + rec_start + offsetof(ShiftUi4CmdHeader, total_bytes),
                  &total, sizeof(total));
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_TEXT) {
      const auto& t = cmd.text;
      std::vector<uint16_t> utf16_tmp;
      const uint16_t* utf16_ptr = nullptr;
      uint32_t utf16_len = 0u;
      if (!t.text_utf16le.empty()) {
        utf16_ptr = t.text_utf16le.data();
        utf16_len = static_cast<uint32_t>(t.text_utf16le.size());
      } else if (!t.text_utf8.empty()) {
        utf16_tmp = Utf8ToUtf16LeFallback(t.text_utf8);
        utf16_ptr = utf16_tmp.data();
        utf16_len = static_cast<uint32_t>(utf16_tmp.size());
      }

      if (utf16_len == 0u || utf16_ptr == nullptr) {
        continue;  // Filter empty strings identically in binary & JSON for L1 = 0 parity (#484).
      }

      ShiftUi4CmdDrawText dt{};
      dt.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_DRAW_TEXT);
      std::memcpy(dt.world, t.world, sizeof(dt.world));
      std::memcpy(dt.view, t.view, sizeof(dt.view));
      std::memcpy(dt.proj, t.proj, sizeof(dt.proj));
      dt.rs = t.rs;
      dt.effects = t.effects;
      dt.font_style_id = t.font_style_id;
      dt.box_w = t.box_width_px;
      dt.box_h = t.box_height_px;
      dt.explicit_w = t.explicit_w;
      dt.explicit_h = t.explicit_h;
      dt.box_mode = t.box_mode;
      dt.horz_align = t.horz_align;
      dt.vert_align = t.vert_align;
      dt.size_px = t.size_px;
      dt.tracking = t.tracking;
      dt.leading = t.leading;
      dt.scroll_h = t.horz_scroll;
      dt.scroll_v = t.vert_scroll;
      dt.color_argb = t.color_argb;
      dt.xy_offset[0] = static_cast<int32_t>(std::lround(t.xy_offset[0]));
      dt.xy_offset[1] = static_cast<int32_t>(std::lround(t.xy_offset[1]));
      dt.font_name_bytes = static_cast<uint32_t>(t.font_name.size());
      dt.utf16_chars = utf16_len;

      AppendBytes(packed_binary_, &dt, sizeof(dt));
      if (!t.font_name.empty()) {
        AppendBytes(packed_binary_, t.font_name.data(), t.font_name.size());
      }
      AppendZeroPadTo4(packed_binary_);
      if (utf16_len > 0u && utf16_ptr != nullptr) {
        AppendBytes(packed_binary_, utf16_ptr, static_cast<size_t>(utf16_len) * sizeof(uint16_t));
      }
      AppendZeroPadTo4(packed_binary_);
      const uint32_t total = static_cast<uint32_t>(packed_binary_.size() - rec_start);
      std::memcpy(packed_binary_.data() + rec_start + offsetof(ShiftUi4CmdHeader, total_bytes),
                  &total, sizeof(total));
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_OVERLAY) {
      const auto& ov = cmd.overlay;
      const uint32_t stride = (ov.vertex_stride == 16u || ov.vertex_stride == 32u)
                                  ? ov.vertex_stride
                                  : 16u;
      if (ov.vertex_count == 0u ||
          ov.vertex_bytes.size() < static_cast<size_t>(ov.vertex_count) * stride) {
        continue;
      }
      ShiftUi4CmdDrawOverlay dov{};
      dov.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_DRAW_OVERLAY);
      dov.prim_type = OverlayPrimTypeToWire(ov.prim_type);
      dov.vertex_count = ov.vertex_count;
      dov.vertex_stride = stride;
      dov.tex_path_bytes = static_cast<uint32_t>(ov.tex.vfs_path.size());
      std::memcpy(dov.transform, ov.transform, sizeof(dov.transform));
      dov.uv_scale[0] = ov.uv_scale[0]; dov.uv_scale[1] = ov.uv_scale[1];
      dov.uv_offset[0] = ov.uv_offset[0]; dov.uv_offset[1] = ov.uv_offset[1];
      std::memcpy(dov.diffuse_color, ov.diffuse_color, sizeof(dov.diffuse_color));
      dov.diffuse_color_weight = ov.diffuse_weight;
      dov.texture_weight = ov.texture_weight;
      dov.override_tex_alpha = ov.override_alpha;
      dov.override_tex_alpha_weight = ov.override_alpha_weight;
      std::memcpy(dov.ambient_color, ov.ambient_color, sizeof(dov.ambient_color));
      dov.global_alpha = ov.global_alpha;
      dov.tex.stable_id = ov.tex.guest_key;
      dov.tex.kind = static_cast<uint8_t>(ov.tex.kind);
      dov.tex.is_srgb = ov.tex.is_srgb ? 1u : 0u;
      dov.tex.width = ov.tex.width;
      dov.tex.height = ov.tex.height;
      dov.rs = ov.rs;

      AppendBytes(packed_binary_, &dov, sizeof(dov));
      if (!ov.tex.vfs_path.empty()) {
        AppendBytes(packed_binary_, ov.tex.vfs_path.data(), ov.tex.vfs_path.size());
      }
      AppendZeroPadTo4(packed_binary_);
      AppendBytes(packed_binary_, ov.vertex_bytes.data(),
                  static_cast<size_t>(ov.vertex_count) * stride);
      AppendZeroPadTo4(packed_binary_);
      const uint32_t total = static_cast<uint32_t>(packed_binary_.size() - rec_start);
      std::memcpy(packed_binary_.data() + rec_start + offsetof(ShiftUi4CmdHeader, total_bytes),
                  &total, sizeof(total));
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_CUSTOM_MAP) {
      ShiftUi4CmdCustomMap cm{};
      cm.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_CUSTOM_MAP);
      cm.hdr.total_bytes = static_cast<uint32_t>(sizeof(cm));
      std::memcpy(cm.viewport, cmd.custom.rect, sizeof(cm.viewport));
      cm.map_id = static_cast<uint32_t>(cmd.custom.handle);
      cm.profile_id = cmd.custom.mode_or_track;
      cm.alpha = cmd.custom.alpha;
      AppendBytes(packed_binary_, &cm, sizeof(cm));
      AppendZeroPadTo4(packed_binary_);
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_CUSTOM_MOVIE) {
      ShiftUi4CmdCustomMovie cm{};
      cm.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_CUSTOM_MOVIE);
      cm.hdr.total_bytes = static_cast<uint32_t>(sizeof(cm));
      cm.movie_id = cmd.custom.handle;
      std::memcpy(cm.rect, cmd.custom.rect, sizeof(cm.rect));
      cm.alpha = cmd.custom.alpha;
      AppendBytes(packed_binary_, &cm, sizeof(cm));
      AppendZeroPadTo4(packed_binary_);
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_CUSTOM_PRESENT) {
      ShiftUi4CmdCustomPresent cp{};
      cp.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_CUSTOM_PRESENT);
      cp.hdr.total_bytes = static_cast<uint32_t>(sizeof(cp));
      cp.view_id = cmd.custom.handle;
      std::memcpy(cp.rect, cmd.custom.rect, sizeof(cp.rect));
      cp.alpha = cmd.custom.alpha;
      AppendBytes(packed_binary_, &cp, sizeof(cp));
      AppendZeroPadTo4(packed_binary_);
      ++emitted_count;
    }
    // Host-diagnostic SHIFT_UI4_CMD_OFFSCREEN_RTT (9) stays in JSON oracle export only.
  }

  ShiftUi4FixedFuncCommandStream stream{};
  stream.abi_version = SHIFT_UI4_COMMAND_STREAM_ABI_VERSION;
  stream.frame_index = frame_index_;
  stream.canvas_width = canvas_w_;
  stream.canvas_height = canvas_h_;
  stream.projection_mode = projection_mode;
  stream.command_count = emitted_count;
  stream.command_bytes = packed_binary_.empty() ? nullptr : packed_binary_.data();
  stream.command_bytes_size = static_cast<uint32_t>(packed_binary_.size());
  return stream;
}

std::string Ui4CommandRecorder::ExportFrameJson() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::ostringstream os;
  os << "{\"abi_version\":" << SHIFT_UI4_COMMAND_STREAM_ABI_VERSION
     << ",\"frame_index\":" << frame_index_
     << ",\"canvas\":[" << canvas_w_ << ',' << canvas_h_ << ']'
     << ",\"unresolved_textures\":" << diag_.unresolved_textures
     << ",\"draws\":[";
  bool first = true;
  for (size_t i = 0; i < frame_commands_.size(); ++i) {
    const auto& cmd = frame_commands_[i];
    if (cmd.opcode == SHIFT_UI4_CMD_DRAW_FF_MESH) {
      const auto& m = cmd.ff_mesh;
      const uint32_t stride = (m.vb_stride >= 32u) ? m.vb_stride : 32u;
      if (m.vertex_count == 0u || m.vertex_bytes.size() < static_cast<size_t>(m.vertex_count) * stride) {
        continue;
      }
    } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_TEXT) {
      if (cmd.text.text_utf16le.empty() && cmd.text.text_utf8.empty()) {
        continue;
      }
    } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_OVERLAY) {
      const auto& ov = cmd.overlay;
      const uint32_t stride = (ov.vertex_stride == 16u || ov.vertex_stride == 32u) ? ov.vertex_stride : 16u;
      if (ov.vertex_count == 0u || ov.vertex_bytes.size() < static_cast<size_t>(ov.vertex_count) * stride) {
        continue;
      }
    }
    if (!first) os << ',';
    first = false;
    os << "{\"opcode\":";
    AppendJsonEscaped(os, OpcodeToName(cmd.opcode));
    if (cmd.opcode == SHIFT_UI4_CMD_BEGIN_PASS) {
      os << ",\"rt_mode\":" << cmd.pass_rt_mode
         << ",\"clear_argb\":" << cmd.pass_clear_argb;
    } else if (cmd.opcode == SHIFT_UI4_CMD_CLEAR_DEPTH_OP) {
      os << ",\"depth_value\":" << cmd.clear_depth_value
         << ",\"clear_stencil\":" << int(cmd.clear_depth_stencil)
         << ",\"stencil_value\":" << int(cmd.clear_depth_stencil_value);
    } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_FF_MESH) {
      const auto& m = cmd.ff_mesh;
      os << ",\"world\":"; AppendFloatArray(os, m.world, 16);
      os << ",\"view\":"; AppendFloatArray(os, m.view, 16);
      os << ",\"proj\":"; AppendFloatArray(os, m.proj, 16);
      os << ",\"material\":{\"ambient\":"; AppendFloatArray(os, m.material.ambient, 4);
      os << ",\"diffuse\":"; AppendFloatArray(os, m.material.diffuse, 4);
      os << ",\"emissive\":"; AppendFloatArray(os, m.material.emissive, 4);
      os << ",\"specular\":"; AppendFloatArray(os, m.material.specular, 4);
      os << ",\"specular_power\":" << m.material.specular_power
         << ",\"opacity\":" << m.material.opacity
         << ",\"blur_step\":"; AppendFloatArray(os, m.material.blur_step, 2);
      os << ",\"specular_enabled\":" << int(m.material.specular_enabled) << '}';
      os << ",\"light_count\":" << m.light_count
         << ",\"vertex_count\":" << m.vertex_count
         << ",\"index_count\":" << m.index_count;
      os << ",\"stages\":[";
      for (uint32_t s = 0; s < m.stage_count; ++s) {
        if (s > 0) os << ',';
        const auto& st = m.stages[s];
        os << "{\"tex\":"; AppendTexRefJson(os, st.tex);
        os << ",\"uv_transform\":"; AppendFloatArray(os, st.uv_transform, 16);
        os << ",\"color_stage\":"; AppendFloatArray(os, st.color_stage, 4);
        os << ",\"alpha_stage\":"; AppendFloatArray(os, st.alpha_stage, 4);
        os << ",\"saturation\":" << st.saturation
           << ",\"addr_u\":" << int(st.addr_u)
           << ",\"addr_v\":" << int(st.addr_v)
           << ",\"border_argb\":" << st.border_argb << '}';
      }
      os << "],\"render_state\":"; AppendRenderStateJson(os, m.rs);
    } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_TEXT) {
      const auto& t = cmd.text;
      os << ",\"world\":"; AppendFloatArray(os, t.world, 16);
      os << ",\"font_name\":"; AppendJsonEscaped(os, t.font_name);
      os << ",\"font_style_id\":" << t.font_style_id
         << ",\"text\":"; AppendJsonEscaped(os, t.text_utf8);
      os << ",\"color_argb\":" << t.color_argb
         << ",\"size_px\":" << t.size_px
         << ",\"horz_align\":" << t.horz_align
         << ",\"vert_align\":" << t.vert_align
         << ",\"xy_offset\":"; AppendFloatArray(os, t.xy_offset, 2);
      os << ",\"effects\":{\"shadow_enabled\":" << int(t.effects.shadow_enabled)
         << ",\"shadow_argb\":" << t.effects.shadow_argb
         << ",\"shadow_offset\":"; AppendFloatArray(os, t.effects.shadow_offset, 2);
      os << ",\"outline_enabled\":" << int(t.effects.outline_enabled)
         << ",\"outline_argb\":" << t.effects.outline_argb
         << ",\"outline_thickness\":" << t.effects.outline_thickness
         << ",\"bevel_enabled\":" << int(t.effects.bevel_enabled)
         << ",\"bevel_offset\":"; AppendFloatArray(os, t.effects.bevel_offset, 2);
      os << ",\"bevel_strength\":" << t.effects.bevel_strength << '}';
      os << ",\"render_state\":"; AppendRenderStateJson(os, t.rs);
    } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_OVERLAY) {
      const auto& ov = cmd.overlay;
      os << ",\"prim_type\":"; AppendJsonEscaped(os, ov.prim_type);
      os << ",\"tex\":"; AppendTexRefJson(os, ov.tex);
      os << ",\"global_alpha\":" << ov.global_alpha
         << ",\"vertex_count\":" << ov.vertex_count
         << ",\"render_state\":"; AppendRenderStateJson(os, ov.rs);
    } else {
      const auto& c = cmd.custom;
      os << ",\"handle\":" << c.handle
         << ",\"mode_or_track\":" << c.mode_or_track
         << ",\"label\":"; AppendJsonEscaped(os, c.label);
      os << ",\"rect\":"; AppendFloatArray(os, c.rect, 4);
      os << ",\"alpha\":" << c.alpha;
    }
    os << '}';
  }
  os << "]}";
  return os.str();
}

bool Ui4CommandRecorder::WriteFrameDump(const std::filesystem::path& frame_dir,
                                        const std::string& json_filename) const {
  std::error_code ec;
  std::filesystem::create_directories(frame_dir, ec);
  if (ec) return false;
  const std::string json = ExportFrameJson();
  std::ofstream jf(frame_dir / json_filename, std::ios::binary | std::ios::trunc);
  if (!jf) return false;
  jf.write(json.data(), static_cast<std::streamsize>(json.size()));
  jf.close();
  return static_cast<bool>(jf);
}

bool Ui4CommandRecorder::AppendFrameJsonl(const std::filesystem::path& jsonl_path) const {
  std::error_code ec;
  if (jsonl_path.has_parent_path()) {
    std::filesystem::create_directories(jsonl_path.parent_path(), ec);
    if (ec) return false;
  }
  const std::string json = ExportFrameJson();
  std::ofstream jf(jsonl_path, std::ios::binary | std::ios::app);
  if (!jf) return false;
  jf.write(json.data(), static_cast<std::streamsize>(json.size()));
  jf.put('\n');
  jf.close();
  return static_cast<bool>(jf);
}

Ui4RecorderDiagnostics Ui4CommandRecorder::diagnostics() const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto d = diag_;
  if (textures_ != nullptr) {
    d.unresolved_textures = std::max(d.unresolved_textures, textures_->unresolved_count());
  }
  return d;
}

bool Ui4CommandRecorder::ParseBinaryStreamOpcodes(const ShiftUi4FixedFuncCommandStream& stream,
                                                  std::vector<ShiftUi4CmdOpcode>& out_opcodes) {
  out_opcodes.clear();
  if (stream.abi_version != SHIFT_UI4_COMMAND_STREAM_ABI_VERSION) return false;
  if (stream.command_count == 0) return stream.command_bytes_size == 0;
  if (stream.command_bytes == nullptr) return false;
  uint32_t off = 0;
  while (off < stream.command_bytes_size) {
    if (off + sizeof(ShiftUi4CmdHeader) > stream.command_bytes_size) return false;
    ShiftUi4CmdHeader hdr{};
    std::memcpy(&hdr, stream.command_bytes + off, sizeof(hdr));
    if (hdr.total_bytes < sizeof(ShiftUi4CmdHeader) || (hdr.total_bytes & 3u) != 0u) return false;
    if (hdr.opcode < static_cast<uint32_t>(SHIFT_UI4_CMD_BEGIN_PASS) ||
        hdr.opcode > static_cast<uint32_t>(SHIFT_UI4_CMD_CLEAR_DEPTH_OP)) {
      return false;
    }
    if (off + hdr.total_bytes > stream.command_bytes_size) return false;
    out_opcodes.push_back(static_cast<ShiftUi4CmdOpcode>(hdr.opcode));
    off += hdr.total_bytes;
  }
  return out_opcodes.size() == stream.command_count;
}

}  // namespace cobalt::native_renderer::ui4_bridge
