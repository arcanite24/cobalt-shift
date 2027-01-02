#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cobalt::diagnostics {

// Wait-free single-producer/multi-reader stereo float32 PCM ringbuffer.
// Used for the always-on 10 s (480,000-frame @ 48 kHz) guest Xenos audio tap
// without ever blocking the guest FMOD audio thread.
class LockFreeStereoPcmRing {
 public:
  static constexpr uint32_t kDefaultCapacityFrames = 480000u;  // 10 s @ 48 kHz

  explicit LockFreeStereoPcmRing(uint32_t capacity_frames = kDefaultCapacityFrames)
      : capacity_(capacity_frames > 0u ? capacity_frames : kDefaultCapacityFrames),
        samples_(static_cast<size_t>(capacity_) * 2u, 0.0f) {}

  void Reset() { write_frame_.store(0u, std::memory_order_release); }

  uint32_t capacity_frames() const { return capacity_; }
  uint32_t sample_rate() const { return sample_rate_.load(std::memory_order_relaxed); }
  void set_sample_rate(uint32_t sr) { sample_rate_.store(sr, std::memory_order_relaxed); }

  // Producer-only (never allocates, never locks).
  void Push(const float* interleaved_lr, uint32_t frames) {
    if (!interleaved_lr || frames == 0u) return;
    uint64_t wf = write_frame_.load(std::memory_order_relaxed);
    for (uint32_t i = 0u; i < frames; ++i) {
      const size_t idx = static_cast<size_t>(wf % capacity_) * 2u;
      samples_[idx + 0u] = interleaved_lr[static_cast<size_t>(i) * 2u + 0u];
      samples_[idx + 1u] = interleaved_lr[static_cast<size_t>(i) * 2u + 1u];
      ++wf;
    }
    write_frame_.store(wf, std::memory_order_release);
  }

  // Copies up to max_frames chronologically oldest->newest.
  uint32_t CopyRecent(float* out_interleaved_lr, uint32_t max_frames,
                      uint32_t* out_sample_rate = nullptr) const {
    if (out_sample_rate) *out_sample_rate = sample_rate();
    if (!out_interleaved_lr || max_frames == 0u) return 0u;
    const uint64_t wf = write_frame_.load(std::memory_order_acquire);
    const uint64_t available = (wf < capacity_) ? wf : static_cast<uint64_t>(capacity_);
    const uint32_t n = static_cast<uint32_t>(
        available < static_cast<uint64_t>(max_frames) ? available : max_frames);
    if (n == 0u) return 0u;
    const uint64_t start = wf - n;
    for (uint32_t i = 0u; i < n; ++i) {
      const size_t idx = static_cast<size_t>((start + i) % capacity_) * 2u;
      out_interleaved_lr[static_cast<size_t>(i) * 2u + 0u] = samples_[idx + 0u];
      out_interleaved_lr[static_cast<size_t>(i) * 2u + 1u] = samples_[idx + 1u];
    }
    return n;
  }

 private:
  uint32_t capacity_;
  std::atomic<uint32_t> sample_rate_{48000u};
  std::atomic<uint64_t> write_frame_{0u};
  std::vector<float> samples_;
};

// Writes 16-bit stereo RIFF/WAVE file from interleaved float32 samples clamped to [-1, 1].
bool WriteWavPcm16(const std::filesystem::path& path, const float* interleaved_lr, uint32_t frames,
                   uint32_t sample_rate = 48000u);

std::string EscapeJsonString(std::string_view s);

struct MissingLedgerRow {
  std::string domain;  // "render" or "audio"
  uint32_t category = 0u;
  uint32_t count = 1u;
  uint64_t first_frame = 0u;
  uint64_t last_frame = 0u;
  int32_t car_id = 0;
  float world_pos[3]{};
  std::string key;
  std::string detail;
};

struct TimelineSample {
  uint64_t frame_seq = 0u;
  std::string world;
  std::string car;
  uint32_t camera_mode = 0u;
  float tod_hours = 0.0f;
  float fps = 0.0f;
  float frame_ms = 0.0f;
  float gpu_ms = 0.0f;
  float vram_mb = 0.0f;
  uint32_t upload_queue = 0u;
  std::string renderer = "native";
  bool gameplay_3d = false;
  bool unexpected_xenos_fallback = false;
  std::string fallback_reason;
  double world_pos[3]{};
};

struct BookmarkMeta {
  std::string id;
  uint64_t frame_seq = 0u;
  std::string world;
  std::string car;
  std::vector<std::string> tags;
  std::string note;
  bool deep = false;
  bool audio_only = false;
};

struct SessionBadgeSnapshot {
  bool recording = false;
  bool headless = false;
  double elapsed_sec = 0.0;
  uint32_t bookmarks = 0u;
  uint32_t missing_unique = 0u;
  uint32_t hitches = 0u;
  std::string session_dir;
};

struct QuickTagRequest {
  bool pending = false;
  std::string bookmark_id;
  std::filesystem::path bookmark_dir;
  bool deep = false;
  bool audio_only = false;
};

struct AudioStateSnapshot {
  bool ready = false;
  bool active = false;
  uint64_t blocks_rendered = 0u;
  float peak = 0.0f;
  float avg_block_ms = 0.0f;
  bool radio_off = true;
  std::string active_car;
  std::string now_playing;
  std::string station_name;
  std::string track;
  std::string artist;
};

struct SessionHostCallbacks {
  std::function<void(bool)> set_render_recording;
  std::function<void(bool)> set_audio_recording;
  std::function<void(bool)> set_xenos_audio_tap;
  std::function<void(std::vector<MissingLedgerRow>&)> drain_render_missing;
  std::function<void(std::vector<MissingLedgerRow>&)> drain_audio_missing;
  std::function<uint32_t(std::vector<float>&, uint32_t, uint32_t*)> copy_native_pcm;
  std::function<uint32_t(std::vector<float>&, uint32_t, uint32_t*)> copy_xenos_pcm;
  std::function<TimelineSample(uint32_t& out_proc_fallbacks, uint32_t& out_placeholder_white)>
      sample_timeline;
  std::function<AudioStateSnapshot()> sample_audio_state;
  std::function<std::string()> sample_ui4_json;
  std::function<std::string()> sample_replay_breadcrumb_json;
};

class SessionRecorder {
 public:
  static SessionRecorder& Instance();

  void SetCallbacks(SessionHostCallbacks callbacks);

  bool Start(const std::filesystem::path& session_dir, const std::filesystem::path& user_root,
             bool headless, uint32_t renderer_abi = 28u, uint32_t audio_abi = 10u);
  void Stop();

  bool IsRecording() const { return recording_.load(std::memory_order_acquire); }
  bool IsHeadless() const { return headless_.load(std::memory_order_acquire); }
  std::filesystem::path SessionDir() const;

  void AppendTimelineRow(const TimelineSample& row);
  void AppendMissingRows(const std::vector<MissingLedgerRow>& rows);
  void MaybeRecordAnomaly(const std::string& type_key, uint64_t frame_seq, float frame_ms,
                          const std::string& world, const std::string& reason,
                          bool include_audio_clips = false, double cooldown_sec = 15.0);

  // Allocates bookmarks/BM_NNN_<ts>/, writes audio_last10s_{native,xenos}.wav,
  // audio_state.json, ui4_snapshot.json, replay_breadcrumb.json, and initial bookmark.json.
  std::filesystem::path CreateBookmarkPacket(const BookmarkMeta& meta, std::string* out_id = nullptr);
  bool WriteBookmarkMetadata(const std::filesystem::path& bm_dir, const BookmarkMeta& meta);
  bool UpdateBookmarkTagsAndNote(const std::filesystem::path& bm_dir,
                                 const std::vector<std::string>& tags, const std::string& note);

  void SavePairedAudioClips(const std::filesystem::path& target_dir);
  void RecordExternalBookmarkStats(bool is_hitch);

  SessionBadgeSnapshot GetBadgeSnapshot() const;

  // Quick-tag popup coordination (opened ONLY after frame/audio/manifests are snapped!).
  void QueueQuickTagPopup(const std::string& bm_id, const std::filesystem::path& bm_dir, bool deep,
                          bool audio_only);
  bool ConsumeQuickTagPopup(QuickTagRequest& out_req);
  void SetQuickTagPopupOpen(bool open) { popup_open_.store(open, std::memory_order_release); }
  bool IsQuickTagPopupOpen() const { return popup_open_.load(std::memory_order_acquire); }

  void PollNowForTest();

 private:
  SessionRecorder() = default;
  void SamplerLoop();
  void DrainAndRecordLedgersLocked();
  void SampleTimelineAndAnomalies();
  void WriteSessionManifest();

  mutable std::mutex mutex_;
  std::atomic<bool> recording_{false};
  std::atomic<bool> headless_{false};
  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> popup_open_{false};
  std::filesystem::path session_dir_;
  std::chrono::steady_clock::time_point started_tp_{};
  uint32_t next_bookmark_idx_ = 1u;
  uint32_t bookmark_count_ = 0u;
  uint32_t hitch_count_ = 0u;
  uint32_t last_placeholder_white_ = 0u;
  uint32_t last_proc_fallbacks_ = 0u;
  std::unordered_map<std::string, uint32_t> unique_missing_counts_;
  std::unordered_map<std::string, std::chrono::steady_clock::time_point> anomaly_last_tp_;
  std::unordered_map<std::string, BookmarkMeta> bookmark_meta_cache_;
  QuickTagRequest pending_popup_{};
  SessionHostCallbacks callbacks_{};
  std::thread sampler_thread_;
};

}  // namespace cobalt::diagnostics
