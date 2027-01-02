#include "diagnostics/session_recorder.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace cobalt::diagnostics {
namespace {

void WriteLe16(uint8_t* dst, uint16_t v) {
  dst[0] = static_cast<uint8_t>(v & 0xFFu);
  dst[1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
}

void WriteLe32(uint8_t* dst, uint32_t v) {
  dst[0] = static_cast<uint8_t>(v & 0xFFu);
  dst[1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
  dst[2] = static_cast<uint8_t>((v >> 16u) & 0xFFu);
  dst[3] = static_cast<uint8_t>((v >> 24u) & 0xFFu);
}

std::string FormatUtcIso8601() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t tt = std::chrono::system_clock::to_time_t(now);
  std::tm utc{};
#if defined(_WIN32)
  gmtime_s(&utc, &tt);
#else
  gmtime_r(&tt, &utc);
#endif
  char buf[32]{};
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ", utc.tm_year + 1900,
                utc.tm_mon + 1, utc.tm_mday, utc.tm_hour, utc.tm_min, utc.tm_sec);
  return std::string(buf);
}

std::string FormatCompactStamp() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t tt = std::chrono::system_clock::to_time_t(now);
  std::tm utc{};
#if defined(_WIN32)
  gmtime_s(&utc, &tt);
#else
  gmtime_r(&tt, &utc);
#endif
  char buf[32]{};
  std::snprintf(buf, sizeof(buf), "%04d%02d%02d_%02d%02d%02d", utc.tm_year + 1900, utc.tm_mon + 1,
                utc.tm_mday, utc.tm_hour, utc.tm_min, utc.tm_sec);
  return std::string(buf);
}

std::string FormatTagsArray(const std::vector<std::string>& tags) {
  std::ostringstream oss;
  oss << '[';
  for (size_t i = 0u; i < tags.size(); ++i) {
    if (i > 0u) oss << ',';
    oss << '"' << EscapeJsonString(tags[i]) << '"';
  }
  oss << ']';
  return oss.str();
}

void AppendLine(const std::filesystem::path& path, const std::string& line) {
  std::error_code ec;
  if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream ofs(path, std::ios::app | std::ios::binary);
  if (!ofs.is_open()) return;
  ofs.write(line.data(), static_cast<std::streamsize>(line.size()));
  ofs.put('\n');
}

void WriteTextFile(const std::filesystem::path& path, const std::string& text) {
  std::error_code ec;
  if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream ofs(path, std::ios::trunc | std::ios::binary);
  if (!ofs.is_open()) return;
  ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
}

}  // namespace

std::string EscapeJsonString(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 8u);
  for (char c : s) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (c == '\\') {
      out += "\\\\";
    } else if (c == '"') {
      out += "\\\"";
    } else if (c == '\n') {
      out += "\\n";
    } else if (c == '\r') {
      out += "\\r";
    } else if (c == '\t') {
      out += "\\t";
    } else if (uc >= 0x20u) {
      out.push_back(c);
    }
  }
  return out;
}

bool WriteWavPcm16(const std::filesystem::path& path, const float* interleaved_lr, uint32_t frames,
                   uint32_t sample_rate) {
  if (!interleaved_lr || frames == 0u || sample_rate == 0u) return false;
  std::error_code ec;
  if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
  if (!ofs.is_open()) return false;
  const uint32_t data_bytes = frames * 4u;
  uint8_t hdr[44]{};
  std::memcpy(hdr + 0, "RIFF", 4);
  WriteLe32(hdr + 4, 36u + data_bytes);
  std::memcpy(hdr + 8, "WAVE", 4);
  std::memcpy(hdr + 12, "fmt ", 4);
  WriteLe32(hdr + 16, 16u);
  WriteLe16(hdr + 20, 1u);
  WriteLe16(hdr + 22, 2u);
  WriteLe32(hdr + 24, sample_rate);
  WriteLe32(hdr + 28, sample_rate * 4u);
  WriteLe16(hdr + 32, 4u);
  WriteLe16(hdr + 34, 16u);
  std::memcpy(hdr + 36, "data", 4);
  WriteLe32(hdr + 40, data_bytes);
  ofs.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
  std::vector<int16_t> pcm(static_cast<size_t>(frames) * 2u);
  for (size_t i = 0u; i < pcm.size(); ++i) {
    const float v =
        std::isfinite(interleaved_lr[i]) ? std::clamp(interleaved_lr[i], -1.0f, 1.0f) : 0.0f;
    pcm[i] = static_cast<int16_t>(std::lrintf(v * 32767.0f));
  }
  ofs.write(reinterpret_cast<const char*>(pcm.data()),
            static_cast<std::streamsize>(pcm.size() * sizeof(int16_t)));
  return ofs.good();
}

SessionRecorder& SessionRecorder::Instance() {
  static SessionRecorder inst;
  return inst;
}

void SessionRecorder::SetCallbacks(SessionHostCallbacks callbacks) {
  std::lock_guard<std::mutex> lock(mutex_);
  callbacks_ = std::move(callbacks);
}

bool SessionRecorder::Start(const std::filesystem::path& session_dir,
                            const std::filesystem::path& user_root, bool headless,
                            uint32_t renderer_abi, uint32_t audio_abi) {
  if (recording_.load(std::memory_order_acquire)) return true;
  std::filesystem::path resolved = session_dir;
  if (resolved.empty()) {
    resolved = user_root / "sessions" / ("fm3_" + FormatCompactStamp());
  }
  std::error_code ec;
  std::filesystem::create_directories(resolved / "bookmarks", ec);
  std::filesystem::create_directories(resolved / "anomalies", ec);
  if (ec) return false;

  SessionHostCallbacks cbs_copy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    session_dir_ = resolved;
    started_tp_ = std::chrono::steady_clock::now();
    next_bookmark_idx_ = 1u;
    bookmark_count_ = 0u;
    hitch_count_ = 0u;
    last_placeholder_white_ = 0u;
    last_proc_fallbacks_ = 0u;
    unique_missing_counts_.clear();
    anomaly_last_tp_.clear();
    bookmark_meta_cache_.clear();
    pending_popup_ = {};
    headless_.store(headless, std::memory_order_release);
    stop_requested_.store(false, std::memory_order_release);
    recording_.store(true, std::memory_order_release);
    cbs_copy = callbacks_;
  }

  std::ostringstream man;
  man << "{\n"
      << "  \"schema\": \"shift.playtest_session.v1\",\n"
      << "  \"game\": \"fm3\",\n"
      << "  \"started_utc\": \"" << FormatUtcIso8601() << "\",\n"
      << "  \"renderer_abi\": " << renderer_abi << ",\n"
      << "  \"audio_abi\": " << audio_abi << ",\n"
      << "  \"paired_audio\": true,\n"
      << "  \"headless\": " << (headless ? "true" : "false") << "\n"
      << "}\n";
  WriteTextFile(resolved / "session_manifest.json", man.str());

  if (cbs_copy.set_render_recording) cbs_copy.set_render_recording(true);
  if (cbs_copy.set_audio_recording) cbs_copy.set_audio_recording(true);
  if (cbs_copy.set_xenos_audio_tap) cbs_copy.set_xenos_audio_tap(true);

  sampler_thread_ = std::thread([this]() { SamplerLoop(); });
  return true;
}

void SessionRecorder::Stop() {
  if (!recording_.exchange(false, std::memory_order_acq_rel)) return;
  stop_requested_.store(true, std::memory_order_release);
  if (sampler_thread_.joinable()) sampler_thread_.join();

  SessionHostCallbacks cbs_copy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    DrainAndRecordLedgersLocked();
    cbs_copy = callbacks_;
  }
  if (cbs_copy.set_render_recording) cbs_copy.set_render_recording(false);
  if (cbs_copy.set_audio_recording) cbs_copy.set_audio_recording(false);
  if (cbs_copy.set_xenos_audio_tap) cbs_copy.set_xenos_audio_tap(false);
}

std::filesystem::path SessionRecorder::SessionDir() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return session_dir_;
}

void SessionRecorder::AppendTimelineRow(const TimelineSample& row) {
  std::filesystem::path path;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (session_dir_.empty()) return;
    path = session_dir_ / "timeline.jsonl";
  }
  std::ostringstream oss;
  oss << std::fixed << std::setprecision(3) << "{"
      << "\"utc\":\"" << FormatUtcIso8601() << "\","
      << "\"frame_seq\":" << row.frame_seq << ","
      << "\"world\":\"" << EscapeJsonString(row.world) << "\","
      << "\"car\":\"" << EscapeJsonString(row.car) << "\","
      << "\"camera_mode\":" << row.camera_mode << ","
      << "\"tod_hours\":" << row.tod_hours << ","
      << "\"fps\":" << row.fps << ","
      << "\"frame_ms\":" << row.frame_ms << ","
      << "\"gpu_ms\":" << row.gpu_ms << ","
      << "\"vram_mb\":" << row.vram_mb << ","
      << "\"upload_queue\":" << row.upload_queue << ","
      << "\"renderer\":\"" << EscapeJsonString(row.renderer) << "\","
      << "\"gameplay_3d\":" << (row.gameplay_3d ? "true" : "false") << ","
      << "\"unexpected_xenos_fallback\":" << (row.unexpected_xenos_fallback ? "true" : "false")
      << ","
      << "\"fallback_reason\":\"" << EscapeJsonString(row.fallback_reason) << "\","
      << "\"world_pos\":[" << row.world_pos[0] << "," << row.world_pos[1] << ","
      << row.world_pos[2] << "]"
      << "}";
  AppendLine(path, oss.str());
}

void SessionRecorder::AppendMissingRows(const std::vector<MissingLedgerRow>& rows) {
  if (rows.empty()) return;
  std::filesystem::path path;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (session_dir_.empty()) return;
    path = session_dir_ / "missing_ledger.jsonl";
    for (const auto& r : rows) {
      const std::string key = r.domain + ":" + std::to_string(r.category) + ":" + r.key;
      unique_missing_counts_[key] = std::max(unique_missing_counts_[key], r.count);
    }
  }
  for (const auto& r : rows) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(3) << "{"
        << "\"domain\":\"" << EscapeJsonString(r.domain) << "\","
        << "\"category\":" << r.category << ","
        << "\"key\":\"" << EscapeJsonString(r.key) << "\","
        << "\"detail\":\"" << EscapeJsonString(r.detail) << "\","
        << "\"count\":" << r.count << ","
        << "\"first_frame\":" << r.first_frame << ","
        << "\"last_frame\":" << r.last_frame << ","
        << "\"car_id\":" << r.car_id << ","
        << "\"world_pos\":[" << r.world_pos[0] << "," << r.world_pos[1] << "," << r.world_pos[2]
        << "],"
        << "\"cumulative\":true"
        << "}";
    AppendLine(path, oss.str());
  }
}

void SessionRecorder::MaybeRecordAnomaly(const std::string& type_key, uint64_t frame_seq,
                                         float frame_ms, const std::string& world,
                                         const std::string& reason, bool include_audio_clips,
                                         double cooldown_sec) {
  const auto now = std::chrono::steady_clock::now();
  std::filesystem::path target_dir;
  std::string anom_name;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (session_dir_.empty()) return;
    const auto it = anomaly_last_tp_.find(type_key);
    if (it != anomaly_last_tp_.end()) {
      const double elapsed = std::chrono::duration<double>(now - it->second).count();
      if (elapsed < cooldown_sec) return;
    }
    anomaly_last_tp_[type_key] = now;
    if (type_key == "hitch") ++hitch_count_;
    anom_name = type_key + "_f" + std::to_string(frame_seq) + "_" + FormatCompactStamp();
    target_dir = session_dir_ / "anomalies" / anom_name;
  }

  std::ostringstream oss;
  oss << std::fixed << std::setprecision(2) << "{\n"
      << "  \"kind\": \"" << EscapeJsonString(type_key) << "\",\n"
      << "  \"utc\": \"" << FormatUtcIso8601() << "\",\n"
      << "  \"frame_seq\": " << frame_seq << ",\n"
      << "  \"frame_ms\": " << frame_ms << ",\n"
      << "  \"world\": \"" << EscapeJsonString(world) << "\",\n"
      << "  \"reason\": \"" << EscapeJsonString(reason) << "\"\n"
      << "}\n";
  if (include_audio_clips) {
    WriteTextFile(target_dir / "anomaly.json", oss.str());
    SavePairedAudioClips(target_dir);
  } else {
    WriteTextFile(target_dir.parent_path() / (anom_name + ".json"), oss.str());
  }
}

void SessionRecorder::SavePairedAudioClips(const std::filesystem::path& target_dir) {
  SessionHostCallbacks cbs_copy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    cbs_copy = callbacks_;
  }
  constexpr uint32_t kMaxFrames = LockFreeStereoPcmRing::kDefaultCapacityFrames;
  if (cbs_copy.copy_native_pcm) {
    std::vector<float> pcm;
    uint32_t sr = 48000u;
    const uint32_t n = cbs_copy.copy_native_pcm(pcm, kMaxFrames, &sr);
    if (n > 0u) {
      WriteWavPcm16(target_dir / "audio_last10s_native.wav", pcm.data(), n, sr);
    }
  }
  if (cbs_copy.copy_xenos_pcm) {
    std::vector<float> pcm;
    uint32_t sr = 48000u;
    const uint32_t n = cbs_copy.copy_xenos_pcm(pcm, kMaxFrames, &sr);
    if (n > 0u) {
      WriteWavPcm16(target_dir / "audio_last10s_xenos.wav", pcm.data(), n, sr);
    }
  }
  if (cbs_copy.sample_audio_state) {
    const AudioStateSnapshot st = cbs_copy.sample_audio_state();
    std::ostringstream oss;
    oss << "{\n"
        << "  \"ready\": " << (st.ready ? "true" : "false") << ",\n"
        << "  \"active\": " << (st.active ? "true" : "false") << ",\n"
        << "  \"blocks_rendered\": " << st.blocks_rendered << ",\n"
        << "  \"peak\": " << st.peak << ",\n"
        << "  \"avg_block_ms\": " << st.avg_block_ms << ",\n"
        << "  \"radio_off\": " << (st.radio_off ? "true" : "false") << ",\n"
        << "  \"active_car\": \"" << EscapeJsonString(st.active_car) << "\",\n"
        << "  \"now_playing\": \"" << EscapeJsonString(st.now_playing) << "\",\n"
        << "  \"station_name\": \"" << EscapeJsonString(st.station_name) << "\",\n"
        << "  \"track\": \"" << EscapeJsonString(st.track) << "\",\n"
        << "  \"artist\": \"" << EscapeJsonString(st.artist) << "\"\n"
        << "}\n";
    WriteTextFile(target_dir / "audio_state.json", oss.str());
  }
}

std::filesystem::path SessionRecorder::CreateBookmarkPacket(const BookmarkMeta& meta_in,
                                                            std::string* out_id) {
  BookmarkMeta meta = meta_in;
  std::filesystem::path bm_dir;
  SessionHostCallbacks cbs_copy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (session_dir_.empty()) return {};
    char id_buf[64]{};
    std::snprintf(id_buf, sizeof(id_buf), "BM_%03u_%s", next_bookmark_idx_++,
                  FormatCompactStamp().c_str());
    meta.id = id_buf;
    ++bookmark_count_;
    bm_dir = session_dir_ / "bookmarks" / meta.id;
    bookmark_meta_cache_[bm_dir.string()] = meta;
    cbs_copy = callbacks_;
  }
  std::error_code ec;
  std::filesystem::create_directories(bm_dir, ec);
  if (out_id) *out_id = meta.id;

  WriteBookmarkMetadata(bm_dir, meta);
  SavePairedAudioClips(bm_dir);
  if (cbs_copy.sample_ui4_json) {
    WriteTextFile(bm_dir / "ui4_snapshot.json", cbs_copy.sample_ui4_json());
  } else {
    WriteTextFile(bm_dir / "ui4_snapshot.json", "{}\n");
  }
  if (cbs_copy.sample_replay_breadcrumb_json) {
    WriteTextFile(bm_dir / "replay_breadcrumb.json", cbs_copy.sample_replay_breadcrumb_json());
  } else {
    WriteTextFile(bm_dir / "replay_breadcrumb.json", "{}\n");
  }
  return bm_dir;
}

bool SessionRecorder::WriteBookmarkMetadata(const std::filesystem::path& bm_dir,
                                            const BookmarkMeta& meta) {
  std::ostringstream oss;
  oss << "{\n"
      << "  \"id\": \"" << EscapeJsonString(meta.id) << "\",\n"
      << "  \"utc\": \"" << FormatUtcIso8601() << "\",\n"
      << "  \"frame_seq\": " << meta.frame_seq << ",\n"
      << "  \"world\": \"" << EscapeJsonString(meta.world) << "\",\n"
      << "  \"car\": \"" << EscapeJsonString(meta.car) << "\",\n"
      << "  \"tags\": " << FormatTagsArray(meta.tags) << ",\n"
      << "  \"note\": \"" << EscapeJsonString(meta.note) << "\",\n"
      << "  \"deep\": " << (meta.deep ? "true" : "false") << ",\n"
      << "  \"audio_only\": " << (meta.audio_only ? "true" : "false") << "\n"
      << "}\n";
  WriteTextFile(bm_dir / "bookmark.json", oss.str());
  return true;
}

bool SessionRecorder::UpdateBookmarkTagsAndNote(const std::filesystem::path& bm_dir,
                                                const std::vector<std::string>& tags,
                                                const std::string& note) {
  BookmarkMeta meta{};
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = bookmark_meta_cache_.find(bm_dir.string());
    if (it != bookmark_meta_cache_.end()) {
      meta = it->second;
      meta.tags = tags;
      meta.note = note;
      it->second = meta;
    } else {
      meta.id = bm_dir.filename().string();
      meta.tags = tags;
      meta.note = note;
    }
  }
  return WriteBookmarkMetadata(bm_dir, meta);
}

void SessionRecorder::RecordExternalBookmarkStats(bool is_hitch) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (is_hitch) ++hitch_count_;
}

SessionBadgeSnapshot SessionRecorder::GetBadgeSnapshot() const {
  SessionBadgeSnapshot out{};
  std::lock_guard<std::mutex> lock(mutex_);
  out.recording = recording_.load(std::memory_order_acquire);
  out.headless = headless_.load(std::memory_order_acquire);
  if (out.recording) {
    out.elapsed_sec =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - started_tp_).count();
  }
  out.bookmarks = bookmark_count_;
  out.missing_unique = static_cast<uint32_t>(unique_missing_counts_.size());
  out.hitches = hitch_count_;
  out.session_dir = session_dir_.string();
  return out;
}

void SessionRecorder::QueueQuickTagPopup(const std::string& bm_id,
                                         const std::filesystem::path& bm_dir, bool deep,
                                         bool audio_only) {
  if (headless_.load(std::memory_order_acquire)) return;
  std::lock_guard<std::mutex> lock(mutex_);
  pending_popup_.pending = true;
  pending_popup_.bookmark_id = bm_id;
  pending_popup_.bookmark_dir = bm_dir;
  pending_popup_.deep = deep;
  pending_popup_.audio_only = audio_only;
}

bool SessionRecorder::ConsumeQuickTagPopup(QuickTagRequest& out_req) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!pending_popup_.pending) return false;
  out_req = pending_popup_;
  pending_popup_ = {};
  return true;
}

void SessionRecorder::DrainAndRecordLedgersLocked() {
  std::vector<MissingLedgerRow> rows;
  if (callbacks_.drain_render_missing) {
    std::vector<MissingLedgerRow> r;
    callbacks_.drain_render_missing(r);
    rows.insert(rows.end(), r.begin(), r.end());
  }
  if (callbacks_.drain_audio_missing) {
    std::vector<MissingLedgerRow> a;
    callbacks_.drain_audio_missing(a);
    rows.insert(rows.end(), a.begin(), a.end());
  }
  if (rows.empty() || session_dir_.empty()) return;
  const std::filesystem::path path = session_dir_ / "missing_ledger.jsonl";
  for (const auto& r : rows) {
    const std::string key = r.domain + ":" + std::to_string(r.category) + ":" + r.key;
    unique_missing_counts_[key] = std::max(unique_missing_counts_[key], r.count);
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(3) << "{"
        << "\"domain\":\"" << EscapeJsonString(r.domain) << "\","
        << "\"category\":" << r.category << ","
        << "\"key\":\"" << EscapeJsonString(r.key) << "\","
        << "\"detail\":\"" << EscapeJsonString(r.detail) << "\","
        << "\"count\":" << r.count << ","
        << "\"first_frame\":" << r.first_frame << ","
        << "\"last_frame\":" << r.last_frame << ","
        << "\"car_id\":" << r.car_id << ","
        << "\"world_pos\":[" << r.world_pos[0] << "," << r.world_pos[1] << "," << r.world_pos[2]
        << "],"
        << "\"cumulative\":true"
        << "}";
    AppendLine(path, oss.str());
  }
}

void SessionRecorder::SampleTimelineAndAnomalies() {
  SessionHostCallbacks cbs_copy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    DrainAndRecordLedgersLocked();
    cbs_copy = callbacks_;
  }
  if (!cbs_copy.sample_timeline) return;
  uint32_t proc_fb = 0u;
  uint32_t white_draws = 0u;
  const TimelineSample row = cbs_copy.sample_timeline(proc_fb, white_draws);
  AppendTimelineRow(row);

  if (row.frame_ms >= 50.0f) {
    MaybeRecordAnomaly("hitch", row.frame_seq, row.frame_ms, row.world, "frame_ms_gt_50ms", false);
  }
  if (row.unexpected_xenos_fallback) {
    MaybeRecordAnomaly("xenos_fallback", row.frame_seq, row.frame_ms, row.world,
                       row.fallback_reason.empty() ? "stage4_xenos_fallback" : row.fallback_reason,
                       false);
  }
  bool new_proc = false;
  bool new_white = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (proc_fb > last_proc_fallbacks_) {
      new_proc = true;
      last_proc_fallbacks_ = proc_fb;
    }
    if (white_draws > last_placeholder_white_) {
      new_white = true;
      last_placeholder_white_ = white_draws;
    }
  }
  if (new_proc) {
    MaybeRecordAnomaly("car_procedural_fallback", row.frame_seq, row.frame_ms, row.world,
                       "car_procedural_fallbacks=" + std::to_string(proc_fb), false);
  }
  if (new_white) {
    MaybeRecordAnomaly("placeholder_white_draws", row.frame_seq, row.frame_ms, row.world,
                       "placeholder_white_draws=" + std::to_string(white_draws), false);
  }
}

void SessionRecorder::PollNowForTest() { SampleTimelineAndAnomalies(); }

void SessionRecorder::SamplerLoop() {
  while (!stop_requested_.load(std::memory_order_acquire)) {
    for (int i = 0; i < 10 && !stop_requested_.load(std::memory_order_acquire); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (stop_requested_.load(std::memory_order_acquire)) break;
    SampleTimelineAndAnomalies();
  }
}

}  // namespace cobalt::diagnostics
