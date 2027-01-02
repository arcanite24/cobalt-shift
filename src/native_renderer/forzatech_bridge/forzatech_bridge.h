#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace rex::system {
class IGraphicsSystem;
}

namespace cobalt::native_renderer::forzatech_bridge {

struct MountConfig {
  std::filesystem::path game_root;
  std::filesystem::path tu_path;
  std::filesystem::path dlc_dir;
  std::filesystem::path disc2_path;
  std::filesystem::path cache_dir;
  std::vector<std::filesystem::path> mod_roots;
};

void Install(rex::system::IGraphicsSystem* graphics_system, const MountConfig& mount);
void Uninstall(rex::system::IGraphicsSystem* graphics_system);

void ObserveVdSwap(uint64_t source_frame_seq);
void ObserveSimStepComplete(uint32_t pose_ring_addr, const uint8_t* base);
void ObserveCameraHandoff(uint32_t director_addr, const uint8_t* base);
void ObserveTrackLoad(std::string_view track_name, std::string_view ribbon_name);
void ObserveCarDraw(uint32_t car_obj_addr, const uint8_t* base);
void ObserveRaceSession(uint32_t session_addr);
void ObserveGameMode(uint32_t game_mode);
void RequestParityBundle(std::string_view name);

bool ShouldBypassGuest3dDisplayLists();
bool ShouldBypassGuestDirect3dDraws();
bool ShouldSkipDirect3dDraw(uint32_t device, const uint8_t* base);

void SetViewportAspectScale(float scale);
void SetNarrowView(bool narrow);
void SetGameViewActive(bool active);
void SetMapViewActive(bool active);
void SetPauseMenuOpen(bool open);

void ObserveMovieOpened(std::string_view guest_path, bool skip_requested);
bool IsNativeFmvActive();
bool ConsumeNativeFmvFinished();
void CloseNativeFmv();

bool IsDllLoaded();
bool IsNativeActive();
bool IsNativeFullBypassActive();

struct NativeF3TelemetrySnapshot {
  bool dll_loaded = false;
  bool renderer_ready = false;
  bool bypass_active = false;
  bool full_bypass = false;
  bool fmv_active = false;
  bool pipeline_cache_warm = false;
  bool prime_spawn_ready = false;
  uint32_t bypass_stage = 0u;
  uint32_t quality_preset = 0u;
  uint32_t frame_flags = 0u;
  uint32_t draws_drawn = 0u;
  uint32_t visible_crowd_spectators = 0u;
  char world_spec[96]{};
  char device_name[128]{};
};
void GetF3TelemetrySnapshot(NativeF3TelemetrySnapshot& out);

void NotifySaveDecrypted();
void PrewarmPlayerCar(int32_t car_id, const char* media_name, uint64_t stable_id);
bool ShouldHoldLoadingScreenForPriming();
void RegisterLoadingScreenDeadline(uint32_t renderer_guest_addr);
void TriggerCollisionVfx(const double pos[3], const float normal[3], const float vel[3],
                         float rel_speed_mps, bool should_spark, bool glass_shatter);
void TriggerCollisionVfxEx(const double pos[3], const float normal[3], const float vel[3],
                           float rel_speed_mps, int32_t surface_index, bool is_scrape,
                           bool glass_shatter);
bool SetCarLiveryBlocks(uint64_t stable_id, const uint8_t* data, size_t data_bytes, uint32_t width,
                        uint32_t height, uint32_t format);
bool SetCarDigitalGaugeRgba(uint64_t stable_id, const uint8_t* rgba, uint32_t width,
                            uint32_t height);
bool SetCarDigitalGaugeBlocks(uint64_t stable_id, const uint8_t* data, size_t data_bytes,
                              uint32_t width, uint32_t height, uint32_t format);
void ClearCarDigitalGauge(uint64_t stable_id);
void SetCarDamageEx(uint64_t stable_id, float body_dirt, float tyre_dirt, float overall_damage,
                    uint32_t detached_mask, uint32_t glass_broken_mask,
                    const float glass_damage[5]);
void ResetAutoExposure();

struct GuestRaceStatsSnapshot {
  double race_time_s = 0.0;
  double final_time_s = 0.0;
  float progress_01 = 0.0f;
  uint32_t place = 0u;
  uint32_t total_cars = 0u;
  uint32_t lap = 0u;
  uint32_t total_laps = 0u;
  uint8_t ended = 0u;
  uint8_t valid = 0u;
};
void PublishGuestRaceStats(const GuestRaceStatsSnapshot& stats);

struct GuestProfileHudSettings {
  uint8_t metric_units = 1u;
  uint8_t tcs_enabled = 1u;
  uint8_t stm_enabled = 0u;
  uint8_t valid = 0u;
};
void PublishGuestProfileSettings(const GuestProfileHudSettings& settings);

struct DualCaptureMeta {
  uint64_t frame_seq = 0u;
  uint32_t track_id = 0u;
  uint32_t game_mode = 0u;
  uint32_t camera_mode = 0u;
  uint32_t car_id = 0u;
  uint32_t width = 0u;
  uint32_t height = 0u;
  uint32_t resident_draws = 0u;
  uint32_t draws_drawn = 0u;
  uint32_t draws_culled = 0u;
  uint32_t hiz_culled = 0u;
  uint32_t shadow_draws = 0u;
  uint32_t world_chunks = 0u;
  uint32_t world_tex_count = 0u;
  uint32_t upload_queue = 0u;
  uint32_t loaded_cars = 0u;
  uint32_t car_procedural_fallbacks = 0u;
  uint32_t msaa = 0u;
  uint64_t vram_used_bytes = 0u;
  uint64_t vram_budget_bytes = 0u;
  float time_of_day_sec = 0.0f;
  float adapted_luminance = 0.0f;
  float gpu_frame_ms = 0.0f;
  double eye_world[3]{};
  double car_world[3]{};
  bool is_paused = false;
  bool is_showroom = false;
  bool valid = false;
  char car_media_name[64]{};
  char world_name[64]{};
  char prior_renderer[16]{};
  char device_name[128]{};
};

bool BeginDualCapture(std::string* reason_out = nullptr);
bool WaitForDualCaptureReady(DualCaptureMeta& out_meta, uint32_t timeout_ms = 5000u);
void EndDualCapture();
bool IsDualCaptureActive();

struct NativeRenderUiSnapshot {
  bool dll_loaded = false;
  bool renderer_ready = false;
  bool native_active = false;
  bool full_bypass = false;
  bool has_stats = false;
  bool streaming_active = false;
  bool has_tod = false;
  bool has_lut = false;
  uint32_t render_w = 0u;
  uint32_t render_h = 0u;
  uint32_t output_w = 0u;
  uint32_t output_h = 0u;
  uint32_t msaa = 0u;
  uint32_t resident_draws = 0u;
  uint32_t draws_drawn = 0u;
  uint32_t draws_culled = 0u;
  uint32_t hiz_culled = 0u;
  uint32_t shadow_draws = 0u;
  uint32_t world_triangles = 0u;
  uint32_t world_chunks = 0u;
  uint32_t world_tex_count = 0u;
  uint32_t upload_queue = 0u;
  uint32_t loaded_cars = 0u;
  uint32_t car_procedural_fallbacks = 0u;
  uint32_t live_particles = 0u;
  uint32_t skid_segments = 0u;
  uint32_t crowd_spectators = 0u;
  uint32_t active_debris = 0u;
  uint32_t broken_props = 0u;
  uint64_t vram_used_bytes = 0u;
  uint64_t vram_budget_bytes = 0u;
  uint64_t world_tex_bytes = 0u;
  float tod_hours = 0.0f;
  float adapted_luminance = 0.0f;
  float gpu_frame_ms = 0.0f;
  double capture_ms = 0.0;
  double world_pos[3]{};
  char device_name[128]{};
  char features[96]{};
};
void GetNativeRenderUiSnapshot(NativeRenderUiSnapshot& out);
void NotifyDebugOverlayVisible(bool visible);

struct SessionMissingEvent {
  uint32_t category = 0u;
  uint32_t count = 0u;
  uint64_t first_frame = 0u;
  uint64_t last_frame = 0u;
  int32_t car_id = 0;
  float world_pos[3]{};
  char key[128]{};
  char detail[128]{};
};

struct BookmarkContextSnapshot {
  uint64_t frame_seq = 0u;
  uint32_t camera_mode = 0u;
  uint32_t car_id = 0u;
  uint32_t upload_queue = 0u;
  uint32_t car_procedural_fallbacks = 0u;
  float tod_hours = 0.0f;
  float gpu_frame_ms = 0.0f;
  float vram_mb = 0.0f;
  double world_pos[3]{};
  bool gameplay_3d = false;
  bool unexpected_xenos_fallback = false;
  char renderer[16]{};
  char fallback_reason[64]{};
  char world_name[64]{};
  char car_media[64]{};
};

void SetSessionRecordingEnabled(bool enabled);
uint32_t DrainSessionMissingEvents(std::vector<SessionMissingEvent>& out_events,
                                   uint32_t max_events = 256u);
bool DumpCurrentFrameManifest(const std::filesystem::path& out_dir, bool include_depth,
                              std::string* err_out = nullptr);
void GetBookmarkContextSnapshot(BookmarkContextSnapshot& out);

}  // namespace cobalt::native_renderer::forzatech_bridge
