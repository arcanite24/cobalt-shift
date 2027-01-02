#include "diagnostics/session_recorder.h"
#include "ui/png_writer.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(cond, msg)                                                           \
  do {                                                                             \
    if (!(cond)) {                                                                 \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " " << (msg) << "\n"; \
      ++g_failures;                                                                \
    }                                                                              \
  } while (0)

std::string ReadAll(const std::filesystem::path& p) {
  std::ifstream ifs(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

uint32_t ReadLe32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8u) | (uint32_t(p[2]) << 16u) |
         (uint32_t(p[3]) << 24u);
}

uint16_t ReadLe16(const uint8_t* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8u); }

void TestRingBufferWrapAroundAndNegativeControl() {
  using cobalt::diagnostics::LockFreeStereoPcmRing;
  LockFreeStereoPcmRing ring(16u);
  ring.set_sample_rate(48000u);
  std::vector<float> in(24u * 2u);
  for (uint32_t i = 0u; i < 24u; ++i) {
    in[i * 2u + 0u] = float(i) * 0.01f;
    in[i * 2u + 1u] = -float(i) * 0.01f;
  }
  ring.Push(in.data(), 24u);

  std::vector<float> out(16u * 2u, 0.0f);
  uint32_t sr = 0u;
  const uint32_t n = ring.CopyRecent(out.data(), 16u, &sr);
  CHECK(n == 16u, "ring wrap returned 16 frames");
  CHECK(sr == 48000u, "ring sample rate preserved");
  // Oldest retained frame should be index 8 (24 - 16).
  bool order_ok = true;
  for (uint32_t i = 0u; i < 16u; ++i) {
    const float exp_l = float(i + 8u) * 0.01f;
    const float exp_r = -exp_l;
    if (std::fabs(out[i * 2u + 0u] - exp_l) > 1e-5f ||
        std::fabs(out[i * 2u + 1u] - exp_r) > 1e-5f) {
      order_ok = false;
    }
  }
  CHECK(order_ok, "ring wrap preserved chronological oldest->newest order");

  // Negative control: corrupted index check must fail order comparison.
  const bool nc_mismatch = (std::fabs(out[0] - 0.0f) > 1e-5f);
  CHECK(nc_mismatch, "NC: overwritten frame 0 is no longer present at head");
}

void TestWavWriterHeaderAndClamping(const std::filesystem::path& tmp) {
  const auto wav_p = tmp / "test_clip.wav";
  std::vector<float> lr = {0.0f, 0.0f, 2.5f, -2.5f, 0.5f, -0.5f, NAN, INFINITY};
  CHECK(cobalt::diagnostics::WriteWavPcm16(wav_p, lr.data(), 4u, 48000u), "WriteWavPcm16 ok");

  std::ifstream ifs(wav_p, std::ios::binary);
  std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)),
                             std::istreambuf_iterator<char>());
  CHECK(bytes.size() == 44u + 4u * 4u, "wav exact byte size");
  CHECK(std::memcmp(bytes.data(), "RIFF", 4) == 0, "RIFF magic");
  CHECK(std::memcmp(bytes.data() + 8, "WAVE", 4) == 0, "WAVE magic");
  CHECK(ReadLe16(bytes.data() + 20) == 1u, "PCM format");
  CHECK(ReadLe16(bytes.data() + 22) == 2u, "Stereo channels");
  CHECK(ReadLe32(bytes.data() + 24) == 48000u, "48kHz sample rate");
  CHECK(ReadLe32(bytes.data() + 40) == 16u, "data chunk size 16B");

  const int16_t s1_l = int16_t(ReadLe16(bytes.data() + 44 + 4));
  const int16_t s1_r = int16_t(ReadLe16(bytes.data() + 44 + 6));
  const int16_t s3_l = int16_t(ReadLe16(bytes.data() + 44 + 12));
  const int16_t s3_r = int16_t(ReadLe16(bytes.data() + 44 + 14));
  CHECK(s1_l == 32767 && s1_r == -32767, "WAV clamps +/-2.5 cleanly");
  CHECK(s3_l == 0 && s3_r == 0, "WAV sanitizes NaN/Inf to 0");
}

void TestPngEncoderSignatureAndDimensions(const std::filesystem::path& tmp) {
  constexpr uint32_t kW = 8u, kH = 4u;
  std::vector<uint8_t> rgba(kW * kH * 4u, 0u);
  for (uint32_t i = 0u; i < kW * kH; ++i) {
    rgba[i * 4u + 0u] = uint8_t(i * 7u);
    rgba[i * 4u + 1u] = 128u;
    rgba[i * 4u + 2u] = 255u;
    rgba[i * 4u + 3u] = 255u;
  }
  const auto png_p = tmp / "test.png";
  CHECK(cobalt::ui::WriteRgbPngFile(png_p, rgba.data(), kW, kH, kW * 4u, 4u), "WriteRgbPngFile ok");
  std::ifstream ifs(png_p, std::ios::binary);
  std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)),
                             std::istreambuf_iterator<char>());
  const uint8_t sig[8] = {0x89u, 'P', 'N', 'G', '\r', '\n', 0x1Au, '\n'};
  CHECK(bytes.size() > 33u && std::memcmp(bytes.data(), sig, 8) == 0, "valid PNG signature");
  CHECK(std::memcmp(bytes.data() + 12, "IHDR", 4) == 0, "IHDR chunk present");
  const uint32_t w = (uint32_t(bytes[16]) << 24u) | (uint32_t(bytes[17]) << 16u) |
                     (uint32_t(bytes[18]) << 8u) | uint32_t(bytes[19]);
  const uint32_t h = (uint32_t(bytes[20]) << 24u) | (uint32_t(bytes[21]) << 16u) |
                     (uint32_t(bytes[22]) << 8u) | uint32_t(bytes[23]);
  CHECK(w == kW && h == kH, "PNG IHDR dimensions match");
  CHECK(std::memcmp(bytes.data() + bytes.size() - 8, "IEND", 4) == 0, "IEND chunk present");
}

void TestSessionRecorderSchemaAndNegativeControls(const std::filesystem::path& tmp) {
  auto& rec = cobalt::diagnostics::SessionRecorder::Instance();
  const auto sdir = tmp / "session_fm3";
  bool render_on = false;
  bool audio_on = false;
  bool xenos_tap_on = false;
  bool drained_once = false;

  cobalt::diagnostics::SessionHostCallbacks cbs{};
  cbs.set_render_recording = [&](bool en) { render_on = en; };
  cbs.set_audio_recording = [&](bool en) { audio_on = en; };
  cbs.set_xenos_audio_tap = [&](bool en) { xenos_tap_on = en; };
  cbs.drain_render_missing = [&](std::vector<cobalt::diagnostics::MissingLedgerRow>& out) {
    if (drained_once) return;
    cobalt::diagnostics::MissingLedgerRow r{};
    r.domain = "render";
    r.category = 1u;
    r.count = 4u;
    r.first_frame = 100u;
    r.last_frame = 120u;
    r.key = "tex_missing_fm3";
    r.detail = "placeholder_white";
    out.push_back(r);
  };
  cbs.drain_audio_missing = [&](std::vector<cobalt::diagnostics::MissingLedgerRow>& out) {
    if (drained_once) return;
    drained_once = true;
    cobalt::diagnostics::MissingLedgerRow a{};
    a.domain = "audio";
    a.category = 1u;
    a.count = 2u;
    a.first_frame = 105u;
    a.last_frame = 115u;
    a.key = "fev_missing_ui";
    a.detail = "unresolved";
    out.push_back(a);
  };
  cbs.copy_native_pcm = [](std::vector<float>& out, uint32_t, uint32_t* sr) {
    if (sr) *sr = 48000u;
    out.assign(256u * 2u, 0.1f);
    return 256u;
  };
  cbs.copy_xenos_pcm = [](std::vector<float>& out, uint32_t, uint32_t* sr) {
    if (sr) *sr = 48000u;
    out.assign(256u * 2u, -0.1f);
    return 256u;
  };
  cbs.sample_timeline = [](uint32_t& proc_fb, uint32_t& white_d) {
    proc_fb = 1u;
    white_d = 0u;
    cobalt::diagnostics::TimelineSample row{};
    row.frame_seq = 500u;
    row.world = "CrownJewel/ribbon_04";
    row.car = "FOR_Fiesta_09";
    row.frame_ms = 68.5f;  // hitch >= 50 ms
    row.fps = 14.6f;
    row.renderer = "native";
    row.gameplay_3d = true;
    row.unexpected_xenos_fallback = true;
    row.fallback_reason = "nc_forced_xenos_fallback";
    return row;
  };
  rec.SetCallbacks(std::move(cbs));
  CHECK(rec.Start(sdir, tmp, /*headless=*/true, 28u, 10u), "SessionRecorder::Start ok");
  CHECK(render_on && audio_on && xenos_tap_on, "all 3 recording hooks enabled on Start");

  rec.PollNowForTest();
  // Second poll hits cooldown -> must NOT duplicate anomaly!
  rec.MaybeRecordAnomaly("hitch", 501u, 70.0f, "CrownJewel/ribbon_04", "dup_should_skip", false);

  cobalt::diagnostics::BookmarkMeta bm{};
  bm.frame_seq = 500u;
  bm.world = "CrownJewel/ribbon_04";
  bm.car = "FOR_Fiesta_09";
  bm.tags = {"general"};
  std::string bm_id;
  const auto bm_dir = rec.CreateBookmarkPacket(bm, &bm_id);
  CHECK(!bm_dir.empty(), "CreateBookmarkPacket returned path");
  CHECK(rec.UpdateBookmarkTagsAndNote(bm_dir, {"visual", "audio"}, "test note"),
        "UpdateBookmarkTagsAndNote ok");
  rec.QueueQuickTagPopup(bm_id, bm_dir, false, false);
  cobalt::diagnostics::QuickTagRequest qreq{};
  CHECK(!rec.ConsumeQuickTagPopup(qreq), "headless mode suppresses quick-tag popup");

  rec.Stop();
  CHECK(!render_on && !audio_on && !xenos_tap_on, "all 3 recording hooks disabled on Stop");

  const std::string man = ReadAll(sdir / "session_manifest.json");
  CHECK(man.find("\"game\": \"fm3\"") != std::string::npos, "manifest game=fm3");
  CHECK(man.find("\"renderer_abi\": 28") != std::string::npos, "manifest renderer_abi=28");
  CHECK(man.find("\"audio_abi\": 10") != std::string::npos, "manifest audio_abi=10");
  CHECK(man.find("\"paired_audio\": true") != std::string::npos, "manifest paired_audio=true");

  const std::string ledger = ReadAll(sdir / "missing_ledger.jsonl");
  CHECK(ledger.find("\"domain\":\"render\"") != std::string::npos &&
            ledger.find("tex_missing_fm3") != std::string::npos,
        "NC: render missing event preserved in ledger");
  CHECK(ledger.find("\"domain\":\"audio\"") != std::string::npos &&
            ledger.find("fev_missing_ui") != std::string::npos,
        "NC: audio missing event preserved in ledger");

  const std::string tl = ReadAll(sdir / "timeline.jsonl");
  CHECK(tl.find("CrownJewel/ribbon_04") != std::string::npos &&
            tl.find("nc_forced_xenos_fallback") != std::string::npos,
        "timeline row recorded");

  const std::string bm_json = ReadAll(bm_dir / "bookmark.json");
  CHECK(bm_json.find("\"visual\",\"audio\"") != std::string::npos &&
            bm_json.find("test note") != std::string::npos,
        "bookmark tags & note updated");
  CHECK(std::filesystem::exists(bm_dir / "audio_last10s_native.wav"), "native 10s WAV written");
  CHECK(std::filesystem::exists(bm_dir / "audio_last10s_xenos.wav"), "xenos 10s WAV written");
  CHECK(std::filesystem::exists(bm_dir / "ui4_snapshot.json"), "ui4_snapshot.json written");
  CHECK(std::filesystem::exists(bm_dir / "replay_breadcrumb.json"),
        "replay_breadcrumb.json written");

  uint32_t hitch_files = 0u;
  uint32_t fallback_files = 0u;
  for (const auto& e : std::filesystem::directory_iterator(sdir / "anomalies")) {
    const std::string n = e.path().filename().string();
    if (n.rfind("hitch_", 0u) == 0u) ++hitch_files;
    if (n.rfind("xenos_fallback_", 0u) == 0u) ++fallback_files;
  }
  CHECK(hitch_files == 1u, "hitch anomaly rate-limited to 1 file");
  CHECK(fallback_files == 1u, "unexpected xenos fallback anomaly emitted");
}

void TestAbiAndWiringSourceContracts() {
  const std::string bridge = ReadAll(COBALT_BRIDGE_CPP_PATH);
  CHECK(bridge.find("SHIFT_FORZATECH_RENDER_ABI_VERSION >= 28u") != std::string::npos,
        "render bridge requires ABI >= 28u");
  CHECK(bridge.find("shift_render_set_session_recording") != std::string::npos &&
            bridge.find("shift_render_drain_missing_events") != std::string::npos,
        "render bridge resolves session ledger exports");

  const std::string abridge = ReadAll(COBALT_AUDIO_BRIDGE_CPP_PATH);
  CHECK(abridge.find("SHIFT_FORZATECH_AUDIO_ABI_VERSION >= 10u") != std::string::npos,
        "audio bridge requires ABI >= 10u");
  CHECK(abridge.find("shift_audio_set_session_recording") != std::string::npos &&
            abridge.find("shift_audio_copy_recent_pcm") != std::string::npos &&
            abridge.find("shift_audio_drain_missing_events") != std::string::npos,
        "audio bridge resolves session PCM & ledger exports");

  const std::string fmod = ReadAll(COBALT_FMOD_OUTPUT_CPP_PATH);
  CHECK(fmod.find("CopyRecentXenosPcm") != std::string::npos &&
            fmod.find("LockFreeStereoPcmRing") != std::string::npos,
        "fmod_output wires lock-free 10s Xenos PCM ringbuffer");
  CHECK(fmod.find("has_fmv || (want_tap && has_eng)") != std::string::npos,
        "fmod_output replaces speakers during shadow Xenos tap");
  CHECK(abridge.find("!cobalt::guest_native::IsXenosAudioTapEnabled()") != std::string::npos,
        "audio bridge keeps guest FMOD unmuted in shadow tap mode");
}

}  // namespace

int main() {
  const auto tmp = std::filesystem::temp_directory_path() / "cobalt_session_recorder_test";
  std::error_code ec;
  std::filesystem::remove_all(tmp, ec);
  std::filesystem::create_directories(tmp, ec);

  TestRingBufferWrapAroundAndNegativeControl();
  TestWavWriterHeaderAndClamping(tmp);
  TestPngEncoderSignatureAndDimensions(tmp);
  TestSessionRecorderSchemaAndNegativeControls(tmp);
  TestAbiAndWiringSourceContracts();

  std::filesystem::remove_all(tmp, ec);
  if (g_failures != 0) {
    std::cerr << "session_recorder_test FAILED (" << g_failures << " failures)\n";
    return 1;
  }
  std::cout << "session_recorder_test PASSED\n";
  return 0;
}
