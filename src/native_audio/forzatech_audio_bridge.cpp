#include "native_audio/forzatech_audio_bridge.h"

#include "diagnostics.h"
#include "guest_native/guest_native.h"
#include "native_audio/fm3_audio_c7.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <imgui.h>
#include <rex/cvar.h>
#include <rex/input/input.h>
#include <rex/input/input_system.h>
#include <rex/logging/macros.h>
#include <rex/memory.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/ui/overlay/debug_overlay.h>

#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
#include <shift/forzatech_audio_api.h>
#include <shift/forzatech_audio_session_api.h>
static_assert(SHIFT_FORZATECH_AUDIO_ABI_VERSION >= 10u,
              "cobalt-shift native audio bridge requires ForzaTech Audio ABI v10+");
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#endif

REXCVAR_DEFINE_BOOL(
    cobalt_native_audio, true, "Audio",
    "Replace guest FMOD/XMA2 driving audio with Shift Engine native "
    "shift_forzatech_audio.dll (toggleable live in F3 debug overlay)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(
    cobalt_native_audio_dll, "", "Audio",
    "Optional explicit path to shift_forzatech_audio.dll / libshift_forzatech_audio.so")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(
    cobalt_audio_audit, false, "Audio",
    "Log live guest CAudioDynamics snapshot transitions and native audio cue dispatches to JSONL")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(
    cobalt_audio_telemetry_path, "", "Audio",
    "Optional JSONL output path for per-frame paired audio stem & vehicle telemetry (Xenos vs Native)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(cobalt_music, true, "Audio", "Enable music playback").lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(cobalt_mix_engine, 100, "Audio", "Engine volume percent").range(0, 200).lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(cobalt_mix_opponents, 100, "Audio", "Opponents volume percent").range(0, 200).lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(cobalt_mix_tyres, 100, "Audio", "Tyres volume percent").range(0, 200).lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(cobalt_mix_wind, 100, "Audio", "Wind volume percent").range(0, 200).lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(cobalt_mix_ambience, 100, "Audio", "Ambience volume percent").range(0, 200).lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(cobalt_mix_music, 100, "Audio", "Music volume percent").range(0, 200).lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace cobalt::native_audio::forzatech_audio_bridge {
namespace {

std::atomic<bool> g_ready{false};
std::atomic<bool> g_active{false};

#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO

struct AudioApi {
#if defined(_WIN32)
  HMODULE handle = nullptr;
#else
  void* handle = nullptr;
#endif
  decltype(&shift_audio_create) create = nullptr;
  decltype(&shift_audio_destroy) destroy = nullptr;
  decltype(&shift_audio_mount_and_open) mount_and_open = nullptr;
  decltype(&shift_audio_set_world) set_world = nullptr;
  decltype(&shift_audio_swap_car) swap_car = nullptr;
  decltype(&shift_audio_push_vehicle_frame) push_vehicle_frame = nullptr;
  decltype(&shift_audio_push_other_cars) push_other_cars = nullptr;
  decltype(&shift_audio_set_snapshot_mode) set_snapshot_mode = nullptr;
  decltype(&shift_audio_set_race_audio_state) set_race_audio_state = nullptr;
  decltype(&shift_audio_set_master_gain) set_master_gain = nullptr;
  decltype(&shift_audio_set_bus_gains) set_bus_gains = nullptr;
  decltype(&shift_audio_set_full_dynamic_range) set_full_dynamic_range = nullptr;
  decltype(&shift_audio_radio_press) radio_press = nullptr;
  decltype(&shift_audio_radio_select) radio_select = nullptr;
  decltype(&shift_audio_radio_select_track) radio_select_track = nullptr;
  decltype(&shift_audio_set_radio_off) set_radio_off = nullptr;
  decltype(&shift_audio_trigger_ui) trigger_ui = nullptr;
  decltype(&shift_audio_play_ui_event) play_ui_event = nullptr;
  decltype(&shift_audio_trigger_vo) trigger_vo = nullptr;
  decltype(&shift_audio_trigger_satnav) trigger_satnav = nullptr;
  decltype(&shift_audio_trigger_freeroam_stinger) trigger_freeroam_stinger = nullptr;
  decltype(&shift_audio_set_homespace_mode) set_homespace_mode = nullptr;
  decltype(&shift_audio_set_rewinding) set_rewinding = nullptr;
  decltype(&shift_audio_radio_trigger) radio_trigger = nullptr;
  decltype(&shift_audio_trigger_collision) trigger_collision = nullptr;
  decltype(&shift_audio_trigger_landing) trigger_landing = nullptr;
  decltype(&shift_audio_sync_dynamics_snapshots) sync_dynamics_snapshots = nullptr;
  decltype(&shift_audio_sync_auth_mix) sync_auth_mix = nullptr;
  decltype(&shift_audio_set_dialog_ducking) set_dialog_ducking = nullptr;
  decltype(&shift_audio_set_ambience_state) set_ambience_state = nullptr;
  decltype(&shift_audio_push_showcase) push_showcase = nullptr;
  decltype(&shift_audio_trigger_firework) trigger_firework = nullptr;
  decltype(&shift_audio_set_pa_emitter) set_pa_emitter = nullptr;
  decltype(&shift_audio_render_stereo) render_stereo = nullptr;
  decltype(&shift_audio_get_stats) get_stats = nullptr;
  decltype(&shift_audio_set_session_recording) set_session_recording = nullptr;
  decltype(&shift_audio_copy_recent_pcm) copy_recent_pcm = nullptr;
  decltype(&shift_audio_drain_missing_events) drain_missing_events = nullptr;

  bool Load() {
    if (handle) return true;
    std::vector<std::filesystem::path> candidates;
    const std::string override_path = REXCVAR_GET(cobalt_native_audio_dll);
    if (!override_path.empty()) candidates.emplace_back(override_path);
#if defined(_WIN32)
    wchar_t exe_buf[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exe_buf, MAX_PATH) > 0) {
      candidates.push_back(std::filesystem::path(exe_buf).parent_path() /
                           "shift_forzatech_audio.dll");
    }
    if (const char* env = std::getenv("COBALT_SHIFT_FORZATECH_AUDIO_DLL"); env && *env) {
      candidates.emplace_back(env);
    }
#if defined(COBALT_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL)
    candidates.emplace_back(COBALT_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL);
#endif
#else
    if (const char* env = std::getenv("COBALT_SHIFT_FORZATECH_AUDIO_DLL"); env && *env) {
      candidates.emplace_back(env);
    }
    candidates.emplace_back("libshift_forzatech_audio.so");
#endif
    for (const auto& path : candidates) {
      std::error_code ec;
      if (!path.is_absolute() || std::filesystem::exists(path, ec)) {
#if defined(_WIN32)
        handle = LoadLibraryW(path.c_str());
#else
        handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
        if (handle) {
          REXLOG_INFO("ForzaTech native audio loaded: {}", path.string());
          break;
        }
      }
    }
    if (!handle) return false;
    auto sym = [&](const char* name) -> void* {
#if defined(_WIN32)
      return reinterpret_cast<void*>(GetProcAddress(handle, name));
#else
      return dlsym(handle, name);
#endif
    };
    create = reinterpret_cast<decltype(create)>(sym("shift_audio_create"));
    destroy = reinterpret_cast<decltype(destroy)>(sym("shift_audio_destroy"));
    mount_and_open = reinterpret_cast<decltype(mount_and_open)>(sym("shift_audio_mount_and_open"));
    set_world = reinterpret_cast<decltype(set_world)>(sym("shift_audio_set_world"));
    swap_car = reinterpret_cast<decltype(swap_car)>(sym("shift_audio_swap_car"));
    push_vehicle_frame =
        reinterpret_cast<decltype(push_vehicle_frame)>(sym("shift_audio_push_vehicle_frame"));
    push_other_cars =
        reinterpret_cast<decltype(push_other_cars)>(sym("shift_audio_push_other_cars"));
    set_snapshot_mode =
        reinterpret_cast<decltype(set_snapshot_mode)>(sym("shift_audio_set_snapshot_mode"));
    set_race_audio_state =
        reinterpret_cast<decltype(set_race_audio_state)>(sym("shift_audio_set_race_audio_state"));
    set_master_gain =
        reinterpret_cast<decltype(set_master_gain)>(sym("shift_audio_set_master_gain"));
    set_bus_gains =
        reinterpret_cast<decltype(set_bus_gains)>(sym("shift_audio_set_bus_gains"));
    set_full_dynamic_range = reinterpret_cast<decltype(set_full_dynamic_range)>(
        sym("shift_audio_set_full_dynamic_range"));
    radio_press = reinterpret_cast<decltype(radio_press)>(sym("shift_audio_radio_press"));
    radio_select = reinterpret_cast<decltype(radio_select)>(sym("shift_audio_radio_select"));
    radio_select_track =
        reinterpret_cast<decltype(radio_select_track)>(sym("shift_audio_radio_select_track"));
    set_radio_off = reinterpret_cast<decltype(set_radio_off)>(sym("shift_audio_set_radio_off"));
    trigger_ui = reinterpret_cast<decltype(trigger_ui)>(sym("shift_audio_trigger_ui"));
    play_ui_event =
        reinterpret_cast<decltype(play_ui_event)>(sym("shift_audio_play_ui_event"));
    trigger_vo = reinterpret_cast<decltype(trigger_vo)>(sym("shift_audio_trigger_vo"));
    trigger_satnav =
        reinterpret_cast<decltype(trigger_satnav)>(sym("shift_audio_trigger_satnav"));
    trigger_freeroam_stinger = reinterpret_cast<decltype(trigger_freeroam_stinger)>(
        sym("shift_audio_trigger_freeroam_stinger"));
    set_homespace_mode =
        reinterpret_cast<decltype(set_homespace_mode)>(sym("shift_audio_set_homespace_mode"));
    set_rewinding = reinterpret_cast<decltype(set_rewinding)>(sym("shift_audio_set_rewinding"));
    radio_trigger = reinterpret_cast<decltype(radio_trigger)>(sym("shift_audio_radio_trigger"));
    trigger_collision =
        reinterpret_cast<decltype(trigger_collision)>(sym("shift_audio_trigger_collision"));
    trigger_landing =
        reinterpret_cast<decltype(trigger_landing)>(sym("shift_audio_trigger_landing"));
    sync_dynamics_snapshots = reinterpret_cast<decltype(sync_dynamics_snapshots)>(
        sym("shift_audio_sync_dynamics_snapshots"));
    sync_auth_mix =
        reinterpret_cast<decltype(sync_auth_mix)>(sym("shift_audio_sync_auth_mix"));
    set_dialog_ducking =
        reinterpret_cast<decltype(set_dialog_ducking)>(sym("shift_audio_set_dialog_ducking"));
    set_ambience_state =
        reinterpret_cast<decltype(set_ambience_state)>(sym("shift_audio_set_ambience_state"));
    push_showcase =
        reinterpret_cast<decltype(push_showcase)>(sym("shift_audio_push_showcase"));
    trigger_firework =
        reinterpret_cast<decltype(trigger_firework)>(sym("shift_audio_trigger_firework"));
    set_pa_emitter =
        reinterpret_cast<decltype(set_pa_emitter)>(sym("shift_audio_set_pa_emitter"));
    render_stereo = reinterpret_cast<decltype(render_stereo)>(sym("shift_audio_render_stereo"));
    get_stats = reinterpret_cast<decltype(get_stats)>(sym("shift_audio_get_stats"));
    set_session_recording = reinterpret_cast<decltype(set_session_recording)>(
        sym("shift_audio_set_session_recording"));
    copy_recent_pcm =
        reinterpret_cast<decltype(copy_recent_pcm)>(sym("shift_audio_copy_recent_pcm"));
    drain_missing_events = reinterpret_cast<decltype(drain_missing_events)>(
        sym("shift_audio_drain_missing_events"));
    if (!create || !destroy || !mount_and_open || !push_vehicle_frame || !render_stereo) {
      Unload();
      return false;
    }
    return true;
  }

  void Unload() {
    if (handle) {
#if defined(_WIN32)
      FreeLibrary(handle);
#else
      dlclose(handle);
#endif
      handle = nullptr;
    }
    create = nullptr;
    destroy = nullptr;
    mount_and_open = nullptr;
    set_world = nullptr;
    swap_car = nullptr;
    push_vehicle_frame = nullptr;
    push_other_cars = nullptr;
    set_snapshot_mode = nullptr;
    set_race_audio_state = nullptr;
    set_master_gain = nullptr;
    set_bus_gains = nullptr;
    set_full_dynamic_range = nullptr;
    radio_press = nullptr;
    radio_select = nullptr;
    radio_select_track = nullptr;
    set_radio_off = nullptr;
    trigger_ui = nullptr;
    play_ui_event = nullptr;
    trigger_vo = nullptr;
    trigger_satnav = nullptr;
    trigger_freeroam_stinger = nullptr;
    set_homespace_mode = nullptr;
    set_rewinding = nullptr;
    radio_trigger = nullptr;
    trigger_collision = nullptr;
    trigger_landing = nullptr;
    sync_dynamics_snapshots = nullptr;
    sync_auth_mix = nullptr;
    set_dialog_ducking = nullptr;
    set_ambience_state = nullptr;
    push_showcase = nullptr;
    trigger_firework = nullptr;
    render_stereo = nullptr;
    get_stats = nullptr;
    set_session_recording = nullptr;
    copy_recent_pcm = nullptr;
    drain_missing_events = nullptr;
  }
};

class AudioBridgeState {
 public:
  void SetSessionRecordingEnabled(bool enabled) {
    session_recording_enabled_.store(enabled, std::memory_order_release);
    std::lock_guard<std::mutex> lock(mutex_);
    if (ctx_ && api_.set_session_recording) {
      api_.set_session_recording(ctx_, enabled ? 1u : 0u);
    }
  }

  uint32_t CopyRecentNativePcm(std::vector<float>& out, uint32_t max_frames,
                               uint32_t* out_sample_rate) {
    out.clear();
    if (max_frames == 0u) return 0u;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!ctx_ || !api_.copy_recent_pcm) return 0u;
    out.resize(static_cast<size_t>(max_frames) * 2u, 0.0f);
    uint32_t sr = 48000u;
    const uint32_t got = api_.copy_recent_pcm(ctx_, out.data(), max_frames, &sr);
    out.resize(static_cast<size_t>(got) * 2u);
    if (out_sample_rate) *out_sample_rate = sr;
    return got;
  }

  uint32_t DrainSessionMissingEvents(std::vector<AudioSessionMissingEvent>& out,
                                     uint32_t max_events) {
    out.clear();
    if (max_events == 0u) return 0u;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!ctx_ || !api_.drain_missing_events) return 0u;
    std::vector<ShiftAudioMissingEvent> tmp(max_events);
    const uint32_t n = api_.drain_missing_events(ctx_, tmp.data(), max_events);
    out.reserve(n);
    for (uint32_t i = 0u; i < n; ++i) {
      AudioSessionMissingEvent ev{};
      ev.category = tmp[i].category;
      ev.count = tmp[i].count;
      ev.first_frame = tmp[i].first_frame;
      ev.last_frame = tmp[i].last_frame;
      ev.car_id = tmp[i].car_id;
      std::memcpy(ev.world_pos, tmp[i].world_pos, sizeof(ev.world_pos));
      std::memcpy(ev.key, tmp[i].key, sizeof(ev.key));
      std::memcpy(ev.detail, tmp[i].detail, sizeof(ev.detail));
      ev.key[sizeof(ev.key) - 1u] = '\0';
      ev.detail[sizeof(ev.detail) - 1u] = '\0';
      out.push_back(ev);
    }
    return n;
  }

  std::atomic<bool> session_recording_enabled_{false};
  void Install(const MountConfig& mount) {
    std::lock_guard<std::mutex> lock(mutex_);
    mount_ = mount;
    installed_ = true;
    shutting_down_.store(false, std::memory_order_release);
  }

  void Uninstall() {
    shutting_down_.store(true, std::memory_order_release);
    SetOwned(false);
    cobalt::guest_native::SetNativeAudioEngineSource(nullptr, nullptr);
    g_ready.store(false, std::memory_order_release);
    JoinThreads();
    std::lock_guard<std::mutex> lock(mutex_);
    if (ctx_ && api_.destroy) {
      api_.destroy(ctx_);
      ctx_ = nullptr;
    }
    if (telemetry_ofs_.is_open()) {
      telemetry_ofs_.flush();
      telemetry_ofs_.close();
    }
    telemetry_path_.clear();
    api_.Unload();
    installed_ = false;
  }

  void RecordAudioTelemetryLocked(const DrivingAudioInput& in, bool native_active) {
    const std::string want = REXCVAR_GET(cobalt_audio_telemetry_path);
    if (want.empty()) return;
    if (want != telemetry_path_) {
      if (telemetry_ofs_.is_open()) {
        telemetry_ofs_.flush();
        telemetry_ofs_.close();
      }
      std::error_code ec;
      const auto p = std::filesystem::path(want);
      if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
      telemetry_ofs_.open(p, std::ios::binary | std::ios::trunc);
      telemetry_path_ = want;
      telemetry_frame_ = 0u;
    }
    if (!telemetry_ofs_.is_open()) return;
    float max_slip = 0.0f;
    uint32_t max_surface = 0u;
    for (int w = 0; w < 4; ++w) {
      const float s = std::max(std::fabs(in.wheels[w].slip_ratio),
                               std::fabs(in.wheels[w].slip_angle));
      if (s > max_slip) {
        max_slip = s;
        max_surface = in.wheels[w].surface_index;
      }
    }
    ShiftAudioStats st{};
    const bool has_stats = (native_active && ctx_ && api_.get_stats && api_.get_stats(ctx_, &st) == 0);
    const float peak = has_stats ? st.peak : 0.0f;
    char line[896];
    const bool armed = cobalt::guest_native::IsAudioDumpWavArmed();
    const char* fmod_mode = cobalt::guest_native::IsFmodOutputLastNative() ? "native" : "guest";
    const int n = std::snprintf(
        line, sizeof(line),
        "{\"frame\":%llu,\"native_audio\":%s,\"audio_dump_armed\":%s,\"fmod_mode\":\"%s\","
        "\"valid_driving\":%s,\"in_race\":%s,\"paused\":%s,"
        "\"rewinding\":%s,\"vo_ducking\":%s,\"world\":\"%s\",\"ribbon\":\"%s\",\"car\":\"%s\","
        "\"rpm\":%.1f,\"redline_rpm\":%.1f,\"speed_mps\":%.3f,\"gear\":%d,\"throttle\":%.3f,"
        "\"engine_torque\":%.3f,\"cockpit\":%s,"
        "\"max_wheel_slip\":%.3f,\"surface_index\":%u,\"other_cars\":%u,\"peak\":%.4f,"
        "\"bus_gains\":{\"engine\":%.2f,\"opponents\":%.2f,\"tyres\":%.2f,\"wind\":%.2f,"
        "\"ambience\":%.2f,\"music\":%.2f}}\n",
        static_cast<unsigned long long>(telemetry_frame_++),
        native_active ? "true" : "false",
        armed ? "true" : "false",
        fmod_mode,
        in.valid_driving ? "true" : "false",
        in.in_race ? "true" : "false",
        in.is_paused ? "true" : "false",
        in.is_rewinding ? "true" : "false",
        in.vo_ducking ? "true" : "false",
        in.world_name.c_str(),
        in.ribbon_name.c_str(),
        in.car_media.c_str(),
        in.rpm, in.redline_rpm, in.speed_mps, int(in.gear), in.throttle,
        in.engine_torque, in.is_cockpit ? "true" : "false",
        max_slip, max_surface, static_cast<unsigned>(in.other_cars.size()), peak,
        REXCVAR_GET(cobalt_mix_engine) / 100.0f,
        REXCVAR_GET(cobalt_mix_opponents) / 100.0f,
        REXCVAR_GET(cobalt_mix_tyres) / 100.0f,
        REXCVAR_GET(cobalt_mix_wind) / 100.0f,
        REXCVAR_GET(cobalt_mix_ambience) / 100.0f,
        REXCVAR_GET(cobalt_music) ? (REXCVAR_GET(cobalt_mix_music) / 100.0f) : 0.0f);
    if (n > 0) {
      telemetry_ofs_.write(line, std::min<std::streamsize>(n, sizeof(line) - 1));
      if ((telemetry_frame_ & 15u) == 0u) telemetry_ofs_.flush();
    }
  }

  void UpdateFromGuestScene(const DrivingAudioInput& in) {
    if (!REXCVAR_GET(cobalt_native_audio) || shutting_down_.load(std::memory_order_acquire)) {
      SetOwned(false);
      RecordAudioTelemetryLocked(in, false);
      return;
    }
    if (!in.valid_driving) {
      const int32_t hmode = (in.track_id == 300u)
                                ? 1
                                : ((in.track_id == 301u) ? 2 : ((in.track_id == 304u) ? 3 : 0));
      if (g_ready.load(std::memory_order_acquire) && ctx_) {
        if (api_.set_homespace_mode && hmode != last_homespace_mode_) {
          api_.set_homespace_mode(ctx_, hmode);
          last_homespace_mode_ = hmode;
        }
        if (hmode > 0 && !in.is_paused &&
            !cobalt::native_renderer::forzatech_bridge::IsNativeFmvActive()) {
          if (api_.set_snapshot_mode && last_snap_ != SHIFT_AUDIO_SNAP_UI_INTERIOR) {
            api_.set_snapshot_mode(ctx_, SHIFT_AUDIO_SNAP_UI_INTERIOR);
            last_snap_ = SHIFT_AUDIO_SNAP_UI_INTERIOR;
          }
          if (api_.sync_dynamics_snapshots && in.has_dyn_snapshots) {
            api_.sync_dynamics_snapshots(ctx_, in.dyn_snapshots);
          }
          SetOwned(true);
          return;
        }
      }
      SetOwned(false);
      return;
    }
    if (!init_started_.load(std::memory_order_acquire) && installed_) {
      StartAsyncInit(in);
      return;
    }
    if (!g_ready.load(std::memory_order_acquire)) {
      SetOwned(false);
      return;
    }

    if (!in.world_name.empty() &&
        (in.world_name != last_world_name_ || in.ribbon_name != last_ribbon_name_)) {
      SetWorld(in.world_name.c_str(),
               in.ribbon_name.empty() ? "ribbon_00" : in.ribbon_name.c_str(), in.position);
    }
    if (!in.car_media.empty() && in.car_media != last_car_media_ &&
        !swap_busy_.load(std::memory_order_acquire)) {
      last_car_media_ = in.car_media;
      StartAsyncCarSwap(in.car_media, in.idle_rpm, in.redline_rpm, in.has_turbo,
                        in.has_supercharger);
    }

    ShiftAudioVehicleFrame vf{};
    for (int i = 0; i < 3; ++i) {
      vf.position[i] = in.position[i];
      vf.velocity[i] = in.velocity[i];
      vf.right[i] = in.right[i];
      vf.forward[i] = in.forward[i];
    }
    vf.rpm = in.rpm;
    vf.idle_rpm = in.idle_rpm;
    vf.redline_rpm = in.redline_rpm;
    vf.throttle = in.throttle;
    vf.speed_mps = in.speed_mps;
    vf.gear = in.gear;
    vf.shifting = in.shifting ? 1u : 0u;
    vf.has_turbo = in.has_turbo ? 1u : 0u;
    vf.has_supercharger = in.has_supercharger ? 1u : 0u;
    vf.turbo_psi = in.turbo_psi;
    vf.turbo_norm_rpm = in.turbo_norm_rpm;
    vf.bov_open = in.bov_open ? 1u : 0u;
    vf.supercharger_norm_rpm = in.supercharger_norm_rpm;
    vf.sc_is_centrifugal = in.sc_is_centrifugal ? 1u : 0u;
    vf.clutch_pos = in.clutch_pos;
    vf.gear_ratio = in.gear_ratio;
    vf.top_speed_mph = in.top_speed_mph;
    vf.in_race = in.in_race ? 1u : 0u;
    vf.is_paused = in.is_paused ? 1u : 0u;
    vf.is_cockpit = in.is_cockpit ? 1u : 0u;
    vf.camera_view = in.camera_view;
    vf.engine_torque = in.engine_torque;
    vf.has_engine_torque = in.has_engine_torque ? 1u : 0u;
    vf.is_electric = in.is_electric ? 1u : 0u;
    vf.time_of_day_hours = in.time_of_day_sec / 3600.0f;
    vf.engine_damage = in.engine_damage;
    vf.drivetrain_damage = in.drivetrain_damage;
    vf.active_aero_deploy = in.active_aero_deploy;
    for (int w = 0; w < 4; ++w) {
      vf.wheels[w].slip_ratio = in.wheels[w].slip_ratio;
      vf.wheels[w].slip_angle = in.wheels[w].slip_angle;
      vf.wheels[w].wheel_rpm = in.wheels[w].wheel_rpm;
      vf.wheels[w].load = in.wheels[w].load;
      vf.wheels[w].bottom_out_force = in.wheels[w].bottom_out_force;
      vf.wheels[w].susp_vel = in.wheels[w].susp_vel;
      vf.wheels[w].surface_index = in.wheels[w].surface_index;
      vf.wheels[w].surface_group = in.wheels[w].surface_group;
      vf.wheels[w].contact = in.wheels[w].contact;
    }
    vf.has_camera_pose = in.has_camera_pose ? 1u : 0u;
    if (in.has_camera_pose) {
      for (int i = 0; i < 3; ++i) {
        vf.camera_position[i] = in.camera_position[i];
        vf.camera_right[i] = in.camera_right[i];
        vf.camera_forward[i] = in.camera_forward[i];
      }
    }

    if (ctx_ && api_.push_vehicle_frame) {
      api_.push_vehicle_frame(ctx_, &vf);
      if (api_.push_other_cars) {
        const size_t n = std::min<size_t>(in.other_cars.size(), 32u);
        other_scratch_.resize(n);
        for (size_t i = 0; i < n; ++i) {
          const auto& s = in.other_cars[i];
          auto& d = other_scratch_[i];
          d = {};
          d.car_id = s.car_id;
          for (int k = 0; k < 3; ++k) {
            d.position[k] = s.position[k];
            d.velocity[k] = s.velocity[k];
          }
          d.rpm = s.rpm;
          d.speed_mph = s.speed_mph;
          d.throttle = s.throttle;
          d.slip = s.slip;
          d.is_traffic = s.is_traffic;
          d.archetype = s.archetype;
          d.surface_group = s.surface_group;
          std::snprintf(d.media_name, sizeof(d.media_name), "%s", s.media_name);
          d.idle_rpm = s.idle_rpm;
          d.redline_rpm = s.redline_rpm;
        }
        api_.push_other_cars(ctx_, other_scratch_.data(), uint32_t(n));
      }
      if (api_.set_rewinding && in.is_rewinding != last_rewinding_) {
        last_rewinding_ = in.is_rewinding;
        api_.set_rewinding(ctx_, in.is_rewinding ? 1u : 0u);
      }
      if (api_.set_snapshot_mode) {
        const uint32_t snap =
            in.is_paused
                ? SHIFT_AUDIO_SNAP_PAUSED
                : (in.is_rewinding ? SHIFT_AUDIO_SNAP_REWIND
                                   : (in.in_race ? SHIFT_AUDIO_SNAP_RACE
                                                 : SHIFT_AUDIO_SNAP_FREEROAM));
        if (snap != last_snap_) {
          api_.set_snapshot_mode(ctx_, snap);
          last_snap_ = snap;
        }
      }
      if (api_.set_race_audio_state && in.in_race) {
        const int32_t rmode = in.pre_event ? 1 : 3;
        if (rmode != last_race_mode_) {
          api_.set_race_audio_state(ctx_, rmode, 0, 0, -1.0);
          last_race_mode_ = rmode;
        }
      } else {
        last_race_mode_ = -1;
      }
      if (api_.sync_dynamics_snapshots && in.has_dyn_snapshots) {
        api_.sync_dynamics_snapshots(ctx_, in.dyn_snapshots);
        if (api_.set_master_gain && std::fabs(last_applied_duck_ - 1.0f) > 0.01f) {
          api_.set_master_gain(ctx_, 1.0f);
          last_applied_duck_ = 1.0f;
          duck_gain_ = 1.0f;
        }
        if (api_.set_dialog_ducking) api_.set_dialog_ducking(ctx_, 0u);
        if (REXCVAR_GET(cobalt_audio_audit)) {
          for (int g = 0; g < 9; ++g) {
            if (in.dyn_snapshots[g] != last_audit_snaps_[g]) {
              last_audit_snaps_[g] = in.dyn_snapshots[g];
              diagnostics::RecordEvent("audio.dynamics_snapshot",
                                       {{"group", std::to_string(g)},
                                        {"snapshot_id", std::to_string(in.dyn_snapshots[g])}});
            }
          }
        }
      } else if (api_.set_dialog_ducking) {
        if (in.vo_ducking != last_vo_ducking_) {
          last_vo_ducking_ = in.vo_ducking;
          api_.set_dialog_ducking(ctx_, in.vo_ducking ? 1u : 0u);
          if (REXCVAR_GET(cobalt_audio_audit)) {
            diagnostics::RecordEvent("audio.vo_ducking",
                                     {{"active", in.vo_ducking ? "1" : "0"}});
          }
        }
      }
      if (api_.set_ambience_state) {
        const float cam_t = in.is_cockpit ? 1.0f : 0.0f;
        api_.set_ambience_state(ctx_, in.in_race ? 1.0f : 0.0f, in.pre_event ? 1.0f : 0.0f,
                                cam_t, in.in_race ? 0.85f : 0.25f);
      }
      if (api_.set_homespace_mode) {
        const int32_t hmode = (in.track_id == 300u)
                                  ? 1
                                  : ((in.track_id == 301u) ? 2 : ((in.track_id == 304u) ? 3 : 0));
        if (hmode != last_homespace_mode_) {
          api_.set_homespace_mode(ctx_, hmode);
          last_homespace_mode_ = hmode;
        }
      }
      SyncMixAndRadioLocked(in);
      SyncGuestAuthMixLocked(in);
    }

    const bool want_own =
        in.pure_driving && !in.is_paused && !in.is_rewinding &&
        !cobalt::native_renderer::forzatech_bridge::IsNativeFmvActive();
    if (want_own) {
      if (stable_frames_ < 4u) ++stable_frames_;
    } else {
      stable_frames_ = 0u;
    }
    const bool own = want_own && stable_frames_ >= 4u;
    SetOwned(own);
    if (own) {
      SyncGuestAudioIsolation(true);
    }
    RecordAudioTelemetryLocked(in, own);
  }

  void SetWorld(const char* world_name, const char* ribbon_name, const float spawn_pos[3]) {
    if (!world_name || !*world_name) return;
    const std::string w(world_name);
    const std::string r = (ribbon_name && *ribbon_name) ? std::string(ribbon_name) : std::string("ribbon_00");
    if (!fm3_audio_c7::ShouldSwitchFm3AudioWorld(w, r)) return;
    if (w == last_world_name_ && r == last_ribbon_name_) return;
    last_world_name_ = w;
    last_ribbon_name_ = r;
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.set_world) return;
    const float zero_pos[3]{0.0f, 0.0f, 0.0f};
    if (api_.set_world(ctx_, w.c_str(), r.c_str(), spawn_pos ? spawn_pos : zero_pos) == 0) {
      REXLOG_INFO("ForzaTech native audio switched world to {}/{}", w, r);
    }
  }

  void NotifyNotDriving() {
    stable_frames_ = 0u;
    if (last_rewinding_ && ctx_ && api_.set_rewinding) {
      last_rewinding_ = false;
      api_.set_rewinding(ctx_, 0u);
    }
    if (last_vo_ducking_ && ctx_ && api_.set_dialog_ducking) {
      last_vo_ducking_ = false;
      api_.set_dialog_ducking(ctx_, 0u);
    }
    SetOwned(false);
  }

  void PlayUiEvent(const char* play_name, const char* scene, float gain) {
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.play_ui_event) return;
    api_.play_ui_event(ctx_, play_name, scene, gain);
  }

  void TriggerVo(const char* trigger_id, bool interrupt, int32_t variant) {
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.trigger_vo) return;
    api_.trigger_vo(ctx_, trigger_id, interrupt ? 1u : 0u, variant);
  }

  void TriggerCollision(float rel_speed_mps, const float pos[3], bool is_car_on_car, bool is_break,
                        int16_t surface_type_index, const char* prop_stem) {
    diagnostics::RecordEvent(
        "audio.forzatech_collision_trigger",
        {{"rel_speed_mps", std::to_string(rel_speed_mps)},
         {"is_car_on_car", is_car_on_car ? "1" : "0"},
         {"is_break", is_break ? "1" : "0"},
         {"surface_index", std::to_string(surface_type_index)}});
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.trigger_collision) return;
    api_.trigger_collision(ctx_, rel_speed_mps, pos, is_car_on_car ? 1u : 0u, is_break ? 1u : 0u,
                           surface_type_index, prop_stem);
  }

  void TriggerLanding(float impact_speed_mps, float air_time_s, const float pos[3],
                      uint8_t surface_hint) {
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.trigger_landing) return;
    api_.trigger_landing(ctx_, impact_speed_mps, air_time_s, pos, surface_hint);
  }

  void TriggerFreeroamStinger(uint32_t kind) {
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.trigger_freeroam_stinger) return;
    api_.trigger_freeroam_stinger(ctx_, kind);
  }

  void PushShowcase(const ShowcaseAudioInput& sc) {
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.push_showcase) return;
    ShiftAudioShowcaseState st{};
    st.active = sc.active ? 1u : 0u;
    st.kind = sc.kind;
    for (int k = 0; k < 3; ++k) {
      st.position[k] = sc.position[k];
      st.velocity[k] = sc.velocity[k];
    }
    st.speed_mps = sc.speed_mps;
    st.bank_rad = sc.bank_rad;
    st.pitch_rad = sc.pitch_rad;
    api_.push_showcase(ctx_, &st);
  }

  void TriggerFirework(float dist_m, float pan_lr, float gain) {
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.trigger_firework) return;
    api_.trigger_firework(ctx_, dist_m, pan_lr, gain);
  }

  bool GetRadioHudSnapshot(RadioHudSnapshot& out) {
    out = {};
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.get_stats) return false;
    ShiftAudioStats st{};
    if (api_.get_stats(ctx_, &st) != 0) return false;
    out.station_id = st.radio_station;
    out.off = (st.radio_off != 0u);
    out.popup_alpha = std::clamp(st.radio_popup_alpha, 0.0f, 1.0f);
    out.popup_visible = (out.popup_alpha > 0.005f);
    std::snprintf(out.station_name, sizeof(out.station_name), "%s", st.radio_station_name);
    std::snprintf(out.track, sizeof(out.track), "%s", st.radio_track);
    std::snprintf(out.artist, sizeof(out.artist), "%s", st.radio_artist);
    return true;
  }

  void DrawDebugOverlaySection() {
    const bool enabled = REXCVAR_GET(cobalt_native_audio);
    const bool ready = g_ready.load(std::memory_order_acquire);
    const bool active = g_active.load(std::memory_order_acquire);
    ImGui::Separator();
    const char* status = !enabled ? "OFF (RETAIL FMOD)"
                                  : (active ? "ACTIVE (FMOD IDLE)" : (ready ? "STANDBY" : "LOADING"));
    const ImVec4 col = !enabled ? ImVec4(0.65f, 0.72f, 0.80f, 1.0f)
                                : (active ? ImVec4(0.35f, 0.92f, 0.52f, 1.0f)
                                          : ImVec4(0.95f, 0.75f, 0.30f, 1.0f));
    ImGui::TextColored(col, "Shift Engine Native Audio [%s]", status);
    ImGui::SameLine();
    if (ImGui::SmallButton(enabled ? "Switch to Retail FMOD##na" : "Enable Native Audio##na")) {
      REXCVAR_SET(cobalt_native_audio, !enabled);
    }
    if (enabled && ready && ctx_ && api_.get_stats) {
      ShiftAudioStats st{};
      if (api_.get_stats(ctx_, &st) == 0) {
        ImGui::Text("  Car %s  Blocks %llu  Peak %.2f  Avg %.2fms",
                    st.active_car[0] ? st.active_car : "?",
                    static_cast<unsigned long long>(st.blocks_rendered), st.peak, st.avg_block_ms);
        if (st.now_playing[0]) ImGui::Text("  Radio: %s", st.now_playing);
        if (api_.radio_press) {
          ImGui::SameLine();
          if (ImGui::SmallButton("<##rad_prev")) api_.radio_press(ctx_, -1);
          ImGui::SameLine();
          if (ImGui::SmallButton(">##rad_next")) api_.radio_press(ctx_, +1);
        }
      }
    }
  }

  void GetDebugUiSnapshot(AudioDebugUiSnapshot& out) {
    out = {};
    out.enabled = REXCVAR_GET(cobalt_native_audio);
    out.ready = g_ready.load(std::memory_order_acquire);
    out.active = g_active.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lock(mutex_);
    if (out.ready && ctx_ && api_.get_stats) {
      ShiftAudioStats st{};
      if (api_.get_stats(ctx_, &st) == 0) {
        out.has_stats = true;
        out.blocks_rendered = st.blocks_rendered;
        out.peak = st.peak;
        out.avg_block_ms = st.avg_block_ms;
        std::snprintf(out.active_car, sizeof(out.active_car), "%s", st.active_car);
        std::snprintf(out.now_playing, sizeof(out.now_playing), "%s", st.now_playing);
      }
    }
  }

  void PressRadioFromUi(int dir) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (g_ready.load(std::memory_order_acquire) && ctx_ && api_.radio_press) {
      api_.radio_press(ctx_, dir < 0 ? -1 : +1);
    }
  }

 private:
  static int RenderStereoThunk(void* user, float* out_lr, int frames) {
    auto* self = static_cast<AudioBridgeState*>(user);
    if (!self || !g_ready.load(std::memory_order_acquire) || !self->ctx_ ||
        !self->api_.render_stereo) {
      return 0;
    }
    return self->api_.render_stereo(self->ctx_, out_lr, frames);
  }

  void SyncGuestAudioIsolation(bool isolate) {
    auto* ks = rex::system::kernel_state();
    auto* mem = ks ? ks->memory() : nullptr;
    if (!mem) {
      if (!isolate) guest_isolator_.Reset();
      return;
    }
    auto check_prot = [&](uint32_t addr, uint32_t size, uint32_t need) -> bool {
      if (addr < 0x00010000u || addr >= 0xE0000000u || size == 0u || addr + size < addr) {
        return false;
      }
      auto* heap = mem->LookupHeap(addr);
      if (!heap) return false;
      uint32_t prot = 0u;
      if (!heap->QueryProtect(addr, &prot) || (prot & need) != need) return false;
      const uint32_t end_page = (addr + size - 1u) & ~0xFFFu;
      if (end_page != (addr & ~0xFFFu)) {
        auto* end_heap = mem->LookupHeap(end_page);
        if (!end_heap || !end_heap->QueryProtect(end_page, &prot) || (prot & need) != need) {
          return false;
        }
      }
      return true;
    };
    auto rd_u32 = [&](uint32_t addr, uint32_t& out) -> bool {
      if (!check_prot(addr, 4u, rex::memory::kMemoryProtectRead)) return false;
      const uint8_t* p = mem->TranslateVirtual<const uint8_t*>(addr);
      if (!p) return false;
      uint32_t v = 0u;
      std::memcpy(&v, p, sizeof(v));
      out = rex::byte_swap(v);
      return true;
    };
    auto rd_f32 = [&](uint32_t addr, float& out) -> bool {
      uint32_t bits = 0u;
      if (!rd_u32(addr, bits)) return false;
      out = std::bit_cast<float>(bits);
      return true;
    };
    auto wr_f32 = [&](uint32_t addr, float val) -> bool {
      if (!check_prot(addr, 4u, rex::memory::kMemoryProtectWrite)) return false;
      uint8_t* p = mem->TranslateVirtual<uint8_t*>(addr);
      if (!p) return false;
      const uint32_t swapped = rex::byte_swap(std::bit_cast<uint32_t>(val));
      std::memcpy(p, &swapped, sizeof(swapped));
      return true;
    };
    std::lock_guard<std::mutex> lock(isolator_mutex_);
    const bool was_isolated = guest_isolator_.IsIsolated();
    // Keep guest FMOD categories unmuted in shadow mode while session recording's
    // Xenos audio tap is active so audio_last10s_xenos.wav captures the full mix;
    // fmod_output.cpp replaces speaker output with pure Native stereo PCM.
    const bool effective_isolate = isolate && !cobalt::guest_native::IsXenosAudioTapEnabled();
    (void)guest_isolator_.Sync(effective_isolate, fm3_audio_c7::kAudioEngineSingleton, rd_u32,
                               rd_f32, wr_f32);
    cobalt::guest_native::SetGuestVoPassthroughActive(guest_isolator_.IsIsolated());
    if (was_isolated != guest_isolator_.IsIsolated()) {
      REXLOG_INFO("ForzaTech FM3 guest CAudioEngine selective isolation {} (ae={:08X})",
                  guest_isolator_.IsIsolated() ? "ENABLED (+0x400..+0x42C zeroed; UI/VO preserved)"
                                               : "RESTORED",
                  guest_isolator_.IsolatedEngineAddr());
    }
  }

  void SyncGuestAuthMixLocked(const DrivingAudioInput& in) {
    if (!ctx_ || !api_.sync_auth_mix) return;
    auto* ks = rex::system::kernel_state();
    auto* mem = ks ? ks->memory() : nullptr;
    if (!mem) return;
    auto check_prot = [&](uint32_t addr, uint32_t size) -> bool {
      if (addr < 0x00010000u || addr >= 0xE0000000u || size == 0u || addr + size < addr) {
        return false;
      }
      auto* heap = mem->LookupHeap(addr);
      if (!heap) return false;
      uint32_t prot = 0u;
      return heap->QueryProtect(addr, &prot) &&
             (prot & rex::memory::kMemoryProtectRead) == rex::memory::kMemoryProtectRead;
    };
    auto rd_u32 = [&](uint32_t addr, uint32_t& out) -> bool {
      if (!check_prot(addr, 4u)) return false;
      const uint8_t* p = mem->TranslateVirtual<const uint8_t*>(addr);
      if (!p) return false;
      uint32_t v = 0u;
      std::memcpy(&v, p, sizeof(v));
      out = rex::byte_swap(v);
      return true;
    };
    auto rd_u8 = [&](uint32_t addr, uint8_t& out) -> bool {
      if (!check_prot(addr, 1u)) return false;
      const uint8_t* p = mem->TranslateVirtual<const uint8_t*>(addr);
      if (!p) return false;
      out = *p;
      return true;
    };
    auto rd_f32 = [&](uint32_t addr, float& out) -> bool {
      uint32_t bits = 0u;
      if (!rd_u32(addr, bits)) return false;
      out = std::bit_cast<float>(bits);
      return true;
    };
    ShiftAudioAuthMixDesc mix{};
    bool ok = false;
    {
      std::lock_guard<std::mutex> lock(isolator_mutex_);
      ok = fm3_audio_c7::ReadFm3AuthMixDesc(guest_isolator_, in.is_rewinding,
                                            in.countdown_active || in.pre_event, in.is_cockpit,
                                            rd_u32, rd_u8, rd_f32, mix);
    }
    if (ok && mix.valid) {
      api_.sync_auth_mix(ctx_, &mix);
    }
  }

  void SetOwned(bool own) {
    const bool prev = g_active.exchange(own, std::memory_order_acq_rel);
    if (prev != own) {
      SyncGuestAudioIsolation(own);
      cobalt::guest_native::SetNativeAudioEngineSource(own ? &RenderStereoThunk : nullptr,
                                                               this);
      diagnostics::RecordEvent("audio.forzatech_native_mode", {{"active", own ? "1" : "0"}});
    }
  }

  void StartAsyncInit(const DrivingAudioInput& in) {
    if (init_started_.exchange(true, std::memory_order_acq_rel)) return;
    MountConfig mount_copy;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      mount_copy = mount_;
    }
    const std::string car = in.car_media.empty() ? std::string("AUD_R8_08") : in.car_media;
    const std::string world = in.world_name.empty() ? std::string("LagunaSeca") : in.world_name;
    const std::string ribbon = in.ribbon_name.empty() ? std::string("ribbon_00") : in.ribbon_name;
    const double idle = in.idle_rpm;
    const double red = in.redline_rpm;
    const float sx = in.position[0], sy = in.position[1], sz = in.position[2];
    last_car_media_ = car;
    last_world_name_ = world;
    last_ribbon_name_ = ribbon;
    init_thread_ = std::thread([this, mount_copy, car, world, ribbon, idle, red, sx, sy, sz]() {
      if (shutting_down_.load(std::memory_order_acquire)) return;
      if (!api_.Load()) {
        REXLOG_WARN("ForzaTech native audio DLL not found; keeping guest FMOD");
        return;
      }
      ShiftAudioContext* c = nullptr;
      char err[256]{};
      if (api_.create(SHIFT_FORZATECH_AUDIO_ABI_VERSION, &c, err, sizeof(err)) != 0 || !c) {
        REXLOG_WARN("ForzaTech shift_audio_create failed: {}", err);
        return;
      }
      const std::string game_u8 = mount_copy.game_root.string();
      const std::string tu_u8 = mount_copy.tu_path.string();
      const std::string dlc_u8 = mount_copy.dlc_dir.string();
      const std::string disc2_u8 = mount_copy.disc2_path.string();
      const std::string cache_u8 = mount_copy.cache_dir.string();
      std::vector<std::string> mod_u8;
      std::vector<const char*> mod_ptrs;
      for (const auto& m : mount_copy.mod_roots) {
        if (mod_u8.size() >= SHIFT_AUDIO_MAX_EXTRA_ROOTS) break;
        mod_u8.push_back(m.string());
      }
      for (const auto& s : mod_u8) mod_ptrs.push_back(s.c_str());

      ShiftAudioMountDesc md{};
      md.abi_version = SHIFT_FORZATECH_AUDIO_ABI_VERSION;
      md.sample_rate = 48000u;
      md.game_root = game_u8.c_str();
      md.tu_path = tu_u8.empty() ? nullptr : tu_u8.c_str();
      md.dlc_dir = dlc_u8.empty() ? nullptr : dlc_u8.c_str();
      md.disc2_path = disc2_u8.empty() ? nullptr : disc2_u8.c_str();
      md.cache_dir = cache_u8.empty() ? nullptr : cache_u8.c_str();
      md.world_name = world.c_str();
      md.initial_car_media = car.c_str();
      md.idle_rpm = idle;
      md.redline_rpm = red;
      md.spawn_pos[0] = sx;
      md.spawn_pos[1] = sy;
      md.spawn_pos[2] = sz;
      md.mod_root_count = uint32_t(mod_ptrs.size());
      for (size_t i = 0; i < mod_ptrs.size(); ++i) md.mod_roots[i] = mod_ptrs[i];
      md.title_id = 3u;  // SHIFT_TITLE_FM3
      md.game_id = "fm3";

      if (api_.mount_and_open(c, &md, err, sizeof(err)) != 0) {
        REXLOG_WARN("ForzaTech shift_audio_mount_and_open failed: {}", err);
        api_.destroy(c);
        return;
      }
      if (shutting_down_.load(std::memory_order_acquire)) {
        api_.destroy(c);
        return;
      }
      if (api_.set_world && !ribbon.empty()) {
        const float sp[3]{sx, sy, sz};
        (void)api_.set_world(c, world.c_str(), ribbon.c_str(), sp);
      }
      if (api_.set_session_recording) {
        api_.set_session_recording(
            c, session_recording_enabled_.load(std::memory_order_acquire) ? 1u : 0u);
      }
      ctx_ = c;
      g_ready.store(true, std::memory_order_release);
      REXLOG_INFO("ForzaTech native audio ready (game=fm3, world={}/{}, car={}, disc2={})", world,
                  ribbon, car, disc2_u8.empty() ? "none" : disc2_u8);
      diagnostics::RecordEvent("audio.forzatech_native_ready",
                               {{"world", world}, {"ribbon", ribbon}, {"car", car}});
    });
  }

  void StartAsyncCarSwap(const std::string& car, double idle, double red, bool turbo, bool sc) {
    if (swap_busy_.exchange(true, std::memory_order_acq_rel)) return;
    if (swap_thread_.joinable()) swap_thread_.join();
    swap_thread_ = std::thread([this, car, idle, red, turbo, sc]() {
      if (!shutting_down_.load(std::memory_order_acquire) && ctx_ && api_.swap_car) {
        char err[256]{};
        (void)api_.swap_car(ctx_, car.c_str(), idle, red, turbo ? 1u : 0u, sc ? 1u : 0u, err,
                            sizeof(err));
      }
      swap_busy_.store(false, std::memory_order_release);
    });
  }

  void SyncMixAndRadioLocked(const DrivingAudioInput& in) {
    if (!ctx_) return;
    const int32_t m_eng = REXCVAR_GET(cobalt_mix_engine);
    const int32_t m_opp = REXCVAR_GET(cobalt_mix_opponents);
    const int32_t m_tyr = REXCVAR_GET(cobalt_mix_tyres);
    const int32_t m_wnd = REXCVAR_GET(cobalt_mix_wind);
    const int32_t m_amb = REXCVAR_GET(cobalt_mix_ambience);
    const int32_t m_mus = REXCVAR_GET(cobalt_mix_music);
    if (!mix_synced_ || m_eng != last_mix_[0] || m_opp != last_mix_[1] || m_tyr != last_mix_[2] ||
        m_wnd != last_mix_[3] || m_amb != last_mix_[4] || m_mus != last_mix_[5]) {
      mix_synced_ = true;
      last_mix_[0] = m_eng;
      last_mix_[1] = m_opp;
      last_mix_[2] = m_tyr;
      last_mix_[3] = m_wnd;
      last_mix_[4] = m_amb;
      last_mix_[5] = m_mus;
      if (api_.set_bus_gains) {
        auto pct = [](int32_t v) { return std::clamp(float(v) * 0.01f, 0.0f, 2.0f); };
        api_.set_bus_gains(ctx_, pct(m_eng), pct(m_opp), pct(m_tyr), pct(m_wnd), pct(m_amb),
                           pct(m_mus));
      }
    }
    // Slice C7: Fix inverted cobalt_music logic (cobalt_music=true => radio_off=0, music ON!).
    const bool music_enabled = REXCVAR_GET(cobalt_music);
    const bool radio_off = fm3_audio_c7::ComputeFm3MusicRadioOff(music_enabled);
    if (api_.set_radio_off && int(radio_off) != last_radio_off_) {
      last_radio_off_ = int(radio_off);
      api_.set_radio_off(ctx_, radio_off ? 1u : 0u);
      if (!radio_off) {
        last_guest_station_ = -2;
        last_guest_track_key_.clear();
      }
    }
    if (!radio_off) {
      int32_t off_idx = 7;
      const int32_t guest_st = cobalt::guest_native::GetGuestRadioStation(&off_idx);
      if (guest_st >= 0) {
        if (guest_st != last_guest_station_) {
          const bool user_change = (last_guest_station_ >= 0);
          last_guest_station_ = guest_st;
          if (api_.radio_select) {
            api_.radio_select(ctx_, guest_st, user_change ? 1u : 0u);
          } else if (api_.set_radio_off) {
            api_.set_radio_off(ctx_, guest_st == off_idx ? 1u : 0u);
          }
          diagnostics::RecordEvent(
              "audio.forzatech_radio_sync",
              {{"station", std::to_string(guest_st)}, {"off_index", std::to_string(off_idx)}});
        }
      } else if (api_.radio_select_track) {
        // FM3 UC v0.0.0.8 guest CMusic active track sync (Audio ABI v9).
        SyncGuestMusicTrackLocked();
      } else if (api_.radio_press && mount_.input_system && in.pure_driving && !in.is_paused) {
        rex::input::X_INPUT_STATE st{};
        if (mount_.input_system->GetState(0u, &st) == 0u) {
          const uint16_t btns = static_cast<uint16_t>(st.gamepad.buttons);
          const uint16_t rising = static_cast<uint16_t>(btns & ~prev_buttons_);
          prev_buttons_ = btns;
          if (rising & rex::input::X_INPUT_GAMEPAD_DPAD_RIGHT) {
            api_.radio_press(ctx_, +1);
          } else if (rising & rex::input::X_INPUT_GAMEPAD_DPAD_LEFT) {
            api_.radio_press(ctx_, -1);
          }
        }
      }
    }
  }

  void SyncGuestMusicTrackLocked() {
    if (!ctx_ || !api_.radio_select_track) return;
    auto* ks = rex::system::kernel_state();
    auto* mem = ks ? ks->memory() : nullptr;
    if (!mem) return;
    auto check_prot = [&](uint32_t addr, uint32_t size) -> bool {
      if (addr < 0x00010000u || addr >= 0xE0000000u || size == 0u || addr + size < addr) {
        return false;
      }
      auto* heap = mem->LookupHeap(addr);
      if (!heap) return false;
      uint32_t prot = 0u;
      if (!heap->QueryProtect(addr, &prot) ||
          (prot & rex::memory::kMemoryProtectRead) != rex::memory::kMemoryProtectRead) {
        return false;
      }
      const uint32_t end_page = (addr + size - 1u) & ~0xFFFu;
      if (end_page != (addr & ~0xFFFu)) {
        auto* end_heap = mem->LookupHeap(end_page);
        if (!end_heap || !end_heap->QueryProtect(end_page, &prot) ||
            (prot & rex::memory::kMemoryProtectRead) != rex::memory::kMemoryProtectRead) {
          return false;
        }
      }
      return true;
    };
    auto rd_u32 = [&](uint32_t addr, uint32_t& out) -> bool {
      if (!check_prot(addr, 4u)) return false;
      const uint8_t* p = mem->TranslateVirtual<const uint8_t*>(addr);
      if (!p) return false;
      uint32_t v = 0u;
      std::memcpy(&v, p, sizeof(v));
      out = rex::byte_swap(v);
      return true;
    };
    auto rd_u8 = [&](uint32_t addr, uint8_t& out) -> bool {
      if (!check_prot(addr, 1u)) return false;
      const uint8_t* p = mem->TranslateVirtual<const uint8_t*>(addr);
      if (!p) return false;
      out = *p;
      return true;
    };
    fm3_audio_c7::Fm3GuestMusicTrack cur{};
    if (!fm3_audio_c7::ReadFm3GuestMusicTrack(rd_u32, rd_u8, cur)) return;
    const auto decision =
        fm3_audio_c7::ResolveFm3MusicTrackSyncDecision(last_guest_track_key_, cur);
    if (!decision.should_sync) return;
    last_guest_track_key_ = cur.track_key;
    const int32_t rc = api_.radio_select_track(ctx_, 0, cur.track_key.c_str(), -1, 0u,
                                               decision.user_change ? 1u : 0u);
    diagnostics::RecordEvent("audio.forzatech_music_track_sync",
                             {{"layer", std::to_string(cur.layer)},
                              {"is_intro", cur.is_intro ? "1" : "0"},
                              {"track_key", cur.track_key},
                              {"user_change", decision.user_change ? "1" : "0"},
                              {"rc", std::to_string(rc)}});
  }

  void JoinThreads() {
    if (init_thread_.joinable()) init_thread_.join();
    if (swap_thread_.joinable()) swap_thread_.join();
  }

  std::mutex mutex_;
  std::mutex isolator_mutex_;
  fm3_audio_c7::Fm3GuestCategoryIsolator guest_isolator_{};
  MountConfig mount_{};
  bool installed_ = false;
  AudioApi api_{};
  ShiftAudioContext* ctx_ = nullptr;
  std::thread init_thread_;
  std::thread swap_thread_;
  std::atomic<bool> init_started_{false};
  std::atomic<bool> swap_busy_{false};
  std::atomic<bool> shutting_down_{false};
  std::string last_car_media_;
  std::string last_world_name_;
  std::string last_ribbon_name_;
  uint32_t last_snap_ = UINT32_MAX;
  int32_t last_race_mode_ = -1;
  int32_t last_homespace_mode_ = -1;
  int32_t last_audit_snaps_[9]{-1, -1, -1, -1, -1, -1, -1, -1, -1};
  float duck_gain_ = 1.0f;
  float last_applied_duck_ = 1.0f;
  bool last_vo_ducking_ = false;
  bool last_rewinding_ = false;
  uint32_t stable_frames_ = 0u;
  uint16_t prev_buttons_ = 0u;
  int32_t last_guest_station_ = -2;
  std::string last_guest_track_key_;
  bool mix_synced_ = false;
  int32_t last_mix_[6]{};
  int last_radio_off_ = -1;
  std::vector<ShiftAudioOtherCar> other_scratch_;
  std::ofstream telemetry_ofs_;
  std::string telemetry_path_;
  uint64_t telemetry_frame_ = 0u;
};

AudioBridgeState& State() {
  static AudioBridgeState s;
  return s;
}

#endif  // COBALT_SHIFT_HAS_FORZATECH_AUDIO

}  // namespace

void Install(const MountConfig& mount) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  State().Install(mount);
  rex::ui::RegisterDebugOverlaySection("shift_audio", [] { State().DrawDebugOverlaySection(); });
#else
  (void)mount;
#endif
}

void Uninstall() {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  rex::ui::UnregisterDebugOverlaySection("shift_audio");
  cobalt::guest_native::SetGuestVoPassthroughActive(false);
  cobalt::guest_native::FlushAudioDumpWav();
  State().Uninstall();
#endif
}

void UpdateFromGuestScene(const DrivingAudioInput& input) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  State().UpdateFromGuestScene(input);
#else
  (void)input;
#endif
}

void SetWorld(const char* world_name, const char* ribbon_name, const float spawn_pos[3]) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  State().SetWorld(world_name, ribbon_name, spawn_pos);
#else
  (void)world_name;
  (void)ribbon_name;
  (void)spawn_pos;
#endif
}

void NotifyNotDriving() {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  State().NotifyNotDriving();
#endif
}

void PlayUiEvent(const char* play_name, const char* scene, float gain) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  State().PlayUiEvent(play_name, scene, gain);
#else
  (void)play_name;
  (void)scene;
  (void)gain;
#endif
}

void TriggerVo(const char* trigger_id, bool interrupt, int32_t variant) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  State().TriggerVo(trigger_id, interrupt, variant);
#else
  (void)trigger_id;
  (void)interrupt;
  (void)variant;
#endif
}

void TriggerCollision(float rel_speed_mps, const float pos[3], bool is_car_on_car, bool is_break,
                      int16_t surface_type_index, const char* prop_stem) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  State().TriggerCollision(rel_speed_mps, pos, is_car_on_car, is_break, surface_type_index,
                           prop_stem);
#else
  (void)rel_speed_mps;
  (void)pos;
  (void)is_car_on_car;
  (void)is_break;
  (void)surface_type_index;
  (void)prop_stem;
#endif
}

void TriggerLanding(float impact_speed_mps, float air_time_s, const float pos[3],
                    uint8_t surface_hint) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  State().TriggerLanding(impact_speed_mps, air_time_s, pos, surface_hint);
#else
  (void)impact_speed_mps;
  (void)air_time_s;
  (void)pos;
  (void)surface_hint;
#endif
}

void TriggerFreeroamStinger(uint32_t kind) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  State().TriggerFreeroamStinger(kind);
#else
  (void)kind;
#endif
}

void PushShowcase(const ShowcaseAudioInput& showcase) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  State().PushShowcase(showcase);
#else
  (void)showcase;
#endif
}

void TriggerFirework(float dist_m, float pan_lr, float gain) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  State().TriggerFirework(dist_m, pan_lr, gain);
#else
  (void)dist_m;
  (void)pan_lr;
  (void)gain;
#endif
}

bool GetRadioHudSnapshot(RadioHudSnapshot& out) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  return State().GetRadioHudSnapshot(out);
#else
  out = {};
  return false;
#endif
}

void GetAudioDebugUiSnapshot(AudioDebugUiSnapshot& out) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  State().GetDebugUiSnapshot(out);
#else
  out = {};
#endif
}

void PressRadioFromUi(int dir) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  State().PressRadioFromUi(dir);
#else
  (void)dir;
#endif
}

bool IsReady() { return g_ready.load(std::memory_order_acquire); }
bool IsActive() { return g_active.load(std::memory_order_acquire); }

void SetSessionRecordingEnabled(bool enabled) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  State().SetSessionRecordingEnabled(enabled);
#else
  (void)enabled;
#endif
}

uint32_t CopyRecentNativePcm(std::vector<float>& out_interleaved_lr, uint32_t max_frames,
                             uint32_t* out_sample_rate) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  return State().CopyRecentNativePcm(out_interleaved_lr, max_frames, out_sample_rate);
#else
  out_interleaved_lr.clear();
  (void)max_frames;
  if (out_sample_rate) *out_sample_rate = 48000u;
  return 0u;
#endif
}

uint32_t DrainSessionMissingEvents(std::vector<AudioSessionMissingEvent>& out_events,
                                   uint32_t max_events) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
  return State().DrainSessionMissingEvents(out_events, max_events);
#else
  out_events.clear();
  (void)max_events;
  return 0u;
#endif
}

}  // namespace cobalt::native_audio::forzatech_audio_bridge
