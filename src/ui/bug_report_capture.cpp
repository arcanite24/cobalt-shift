#include "ui/bug_report_capture.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>
#include <thread>
#include <vector>

#include <rex/logging.h>
#include <rex/ui/presenter.h>

#include "diagnostics/session_recorder.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"
#include "ui/png_writer.h"

namespace cobalt::ui {
namespace {

std::atomic<bool> g_capturing{false};

std::string MakeTimestampId() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t tt = std::chrono::system_clock::to_time_t(now);
  std::tm utc{};
#if defined(_WIN32)
  gmtime_s(&utc, &tt);
#else
  gmtime_r(&tt, &utc);
#endif
  char buf[32]{};
  std::snprintf(buf, sizeof(buf), "bug_%04d%02d%02d_%02d%02d%02d", utc.tm_year + 1900,
                utc.tm_mon + 1, utc.tm_mday, utc.tm_hour, utc.tm_min, utc.tm_sec);
  return std::string(buf);
}

void SliceHalfRgba(const rex::ui::RawImage& src, uint32_t x_off, uint32_t w,
                   std::vector<uint8_t>& out) {
  out.resize(static_cast<size_t>(w) * static_cast<size_t>(src.height) * 4u);
  for (uint32_t y = 0u; y < src.height; ++y) {
    const uint8_t* row_src =
        src.data.data() + static_cast<size_t>(y) * src.stride + static_cast<size_t>(x_off) * 4u;
    uint8_t* row_dst = out.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4u;
    std::memcpy(row_dst, row_src, static_cast<size_t>(w) * 4u);
  }
}

void WriteCaptureMetaJson(
    const std::filesystem::path& path, const std::string& id,
    const cobalt::native_renderer::forzatech_bridge::DualCaptureMeta& meta, bool deep,
    bool has_sbs, bool has_manifest) {
  using cobalt::diagnostics::EscapeJsonString;
  std::ostringstream oss;
  oss << "{\n"
      << "  \"id\": \"" << EscapeJsonString(id) << "\",\n"
      << "  \"frame_seq\": " << meta.frame_seq << ",\n"
      << "  \"world\": \"" << EscapeJsonString(meta.world_name) << "\",\n"
      << "  \"car\": \"" << EscapeJsonString(meta.car_media_name) << "\",\n"
      << "  \"car_id\": " << meta.car_id << ",\n"
      << "  \"camera_mode\": " << meta.camera_mode << ",\n"
      << "  \"game_mode\": " << meta.game_mode << ",\n"
      << "  \"width\": " << meta.width << ",\n"
      << "  \"height\": " << meta.height << ",\n"
      << "  \"draws_drawn\": " << meta.draws_drawn << ",\n"
      << "  \"draws_culled\": " << meta.draws_culled << ",\n"
      << "  \"car_procedural_fallbacks\": " << meta.car_procedural_fallbacks << ",\n"
      << "  \"vram_used_bytes\": " << meta.vram_used_bytes << ",\n"
      << "  \"gpu_frame_ms\": " << meta.gpu_frame_ms << ",\n"
      << "  \"eye_world\": [" << meta.eye_world[0] << "," << meta.eye_world[1] << ","
      << meta.eye_world[2] << "],\n"
      << "  \"car_world\": [" << meta.car_world[0] << "," << meta.car_world[1] << ","
      << meta.car_world[2] << "],\n"
      << "  \"prior_renderer\": \"" << EscapeJsonString(meta.prior_renderer) << "\",\n"
      << "  \"device_name\": \"" << EscapeJsonString(meta.device_name) << "\",\n"
      << "  \"deep\": " << (deep ? "true" : "false") << ",\n"
      << "  \"has_side_by_side\": " << (has_sbs ? "true" : "false") << ",\n"
      << "  \"has_native_manifest\": " << (has_manifest ? "true" : "false") << "\n"
      << "}\n";
  std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
  ofs << oss.str();
}

}  // namespace

void CaptureBugReportPair(rex::ui::Presenter* presenter, const std::filesystem::path& user_root,
                          const std::filesystem::path& target_dir, bool deep,
                          const std::string& capture_id, BugReportDoneFn on_done) {
  if (!presenter) {
    if (on_done) on_done(false, {}, capture_id, "Presenter not ready");
    return;
  }
  if (g_capturing.exchange(true)) {
    if (on_done) on_done(false, {}, capture_id, "Capture already in progress");
    return;
  }
  std::thread([presenter, user_root, target_dir, deep, capture_id,
               on_done = std::move(on_done)]() {
    namespace fb = cobalt::native_renderer::forzatech_bridge;
    const std::string id = capture_id.empty() ? MakeTimestampId() : capture_id;
    const std::filesystem::path out_dir =
        target_dir.empty() ? (user_root / "bug_reports" / id) : target_dir;
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);

    std::string reason;
    if (!fb::BeginDualCapture(&reason)) {
      REXLOG_WARN("DualCapture unavailable: {}", reason);
      g_capturing.store(false, std::memory_order_release);
      if (on_done) on_done(false, out_dir, id, reason);
      return;
    }

    fb::DualCaptureMeta meta{};
    const bool ready = fb::WaitForDualCaptureReady(meta, 5000u);
    rex::ui::RawImage sbs;
    bool got_sbs = false;
    if (ready) {
      for (int attempt = 0; attempt < 25; ++attempt) {
        rex::ui::RawImage probe;
        if (presenter->CaptureGuestOutput(probe) && probe.width >= 64u && probe.height >= 64u &&
            (probe.width % 2u) == 0u &&
            (meta.width == 0u || probe.width >= meta.width * 2u - 4u)) {
          sbs = std::move(probe);
          got_sbs = true;
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
      if (!got_sbs) {
        got_sbs = presenter->CaptureGuestOutput(sbs) && sbs.width >= 64u && sbs.height >= 64u;
      }
    }

    std::string manifest_err;
    const bool got_manifest = fb::DumpCurrentFrameManifest(out_dir, deep, &manifest_err);
    fb::EndDualCapture();

    if (got_sbs) {
      WriteRgbPngFile(out_dir / "side_by_side.png", sbs.data.data(), sbs.width, sbs.height,
                      sbs.stride, 4u);
      if ((sbs.width % 2u) == 0u) {
        const uint32_t half_w = sbs.width / 2u;
        std::vector<uint8_t> left;
        std::vector<uint8_t> right;
        SliceHalfRgba(sbs, 0u, half_w, left);
        SliceHalfRgba(sbs, half_w, half_w, right);
        WriteRgbPngFile(out_dir / "xenos.png", left.data(), half_w, sbs.height,
                        static_cast<size_t>(half_w) * 4u, 4u);
        WriteRgbPngFile(out_dir / "native.png", right.data(), half_w, sbs.height,
                        static_cast<size_t>(half_w) * 4u, 4u);
      }
    }

    WriteCaptureMetaJson(out_dir / (target_dir.empty() ? "metadata.json" : "capture_meta.json"),
                         id, meta, deep, got_sbs, got_manifest);
    if (!got_manifest && !manifest_err.empty()) {
      REXLOG_WARN("DualCapture manifest dump warning: {}", manifest_err);
    }
    REXLOG_INFO("DualCapture saved id={} sbs={} manifest={} deep={} dir={}", id, got_sbs ? 1 : 0,
                got_manifest ? 1 : 0, deep ? 1 : 0, out_dir.string());
    g_capturing.store(false, std::memory_order_release);
    if (on_done) {
      on_done(got_sbs, out_dir, id, got_sbs ? "Saved" : (ready ? "Readback failed" : "Timed out"));
    }
  }).detach();
}

void WaitForBugReportCapture() {
  for (int i = 0; i < 200 && g_capturing.load(std::memory_order_acquire); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
  }
}

}  // namespace cobalt::ui
