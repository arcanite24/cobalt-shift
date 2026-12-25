// Cobalt Shift - Forza Motorsport 3 on ShiftGlue

#pragma once

#include <rex/cvar.h>
#include <rex/perf/counter.h>
#include <rex/rex_app.h>

#include <rex/input/input_system.h>
#include <rex/runtime.h>
#include <rex/system/gpu_plugin.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/system/interfaces/graphics.h>
#include <rex/ui/keybinds.h>
#include <rex/ui/presenter.h>
#include <rex/ui/window.h>
#include <rex/ui/windowed_app_context.h>

REXCVAR_DECLARE(std::string, gpu_backend);

// Included by main.cpp only, so the definition lives here.
REXCVAR_DEFINE_BOOL(cobalt_low_end, false, "Cobalt",
                    "Low-end preset for integrated GPUs: drop rendering work that changes the "
                    "image a little, for frame rate (docs/BASELINE.md, \"Low-end\")")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

#include "pad_script.h"
#include "scene_size.h"
#include "disc2_content.h"
#include "utility_drive.h"
#include "crash_dump.h"
#include "diagnostics.h"
#include "fm3_render_test.h"
#include "guest_native/guest_native.h"
#include "native_audio/forzatech_audio_bridge.h"
#include "native_renderer/forzatech_bridge/fm3_c8_promotion.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"
#include "native_renderer/guest_output_renderer.h"
#include "native_renderer/shader_capture.h"
#include "config/host_config.h"
#include "ui/hostui/host_ui.h"
#include "ui/settings_menu.h"
#include "menu_hooks.h"
#include "race_intro_skip.h"

class CobaltShiftApp : public rex::ReXApp {
 public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp> Create(
      rex::ui::WindowedAppContext& ctx) {
    return std::unique_ptr<CobaltShiftApp>(new CobaltShiftApp(ctx, "cobalt_shift",
        PPCImageConfig));
  }

  // The settings the in-game menu (F6) writes, read by the SDK at start.
  // A new file starts with only its header, so a fresh profile runs the
  // defaults below (the bench profiles' baselines).
  void OnConfigurePaths(rex::PathConfig& paths) override {
    cobalt::diagnostics::Initialize(paths.user_data_root);
    paths.config_path = paths.user_data_root / "config" / "cobalt_shift.toml";
    std::error_code error;
    std::filesystem::create_directories(paths.config_path.parent_path(), error);
    if (!std::filesystem::exists(paths.config_path, error)) {
      std::ofstream(paths.config_path)
          << "# Cobalt Shift settings, written by the in-game menu (F6).\n";
    }
    host_config_ = std::make_unique<cobalt::config::HostConfig>(paths.config_path);
  }

  static std::filesystem::path ResolveDisc2MountPath(const std::filesystem::path& game_root) {
    std::error_code ec;
    const std::string content_flag = rex::cvar::GetFlagByName("cobalt_content_root");
    const std::string disc2_flag = rex::cvar::GetFlagByName("cobalt_disc2_root");
    const auto candidates =
        cobalt::native_renderer::forzatech_bridge::fm3_c8_promotion::BuildFm3Disc2Candidates(
            game_root, content_flag, disc2_flag);
    if (!candidates.empty() && std::filesystem::is_directory(candidates[0], ec)) {
      return candidates[0];
    }
    if (candidates.size() > 1 && std::filesystem::exists(candidates[1], ec)) {
      return candidates[1];
    }
    return {};
  }

  // F6, and Back+Start on a pad (the SDK's pad_chord_game_menu), as in
  // Pinyon and Lavender Shift.
  void OnPostSetup() override {
    auto* graphics = runtime() ? runtime()->graphics_system() : nullptr;
    cobalt::native_renderer::InstallGuestOutputRenderer(graphics);
    cobalt::native_renderer::InstallShaderCapture(graphics);
    const std::filesystem::path disc2_mount_path = ResolveDisc2MountPath(game_data_root());
    {
      cobalt::native_renderer::forzatech_bridge::MountConfig mount;
      mount.game_root = game_data_root();
      if (!disc2_mount_path.empty()) {
        mount.disc2_path = disc2_mount_path;
      }
      mount.cache_dir = user_data_root() / "cache" / "native_render";
      cobalt::native_renderer::forzatech_bridge::Install(graphics, mount);
    }
    {
      cobalt::native_audio::forzatech_audio_bridge::MountConfig audio_mount;
      audio_mount.game_root = game_data_root();
      if (!disc2_mount_path.empty()) {
        audio_mount.disc2_path = disc2_mount_path;
      }
      audio_mount.cache_dir = user_data_root() / "cache" / "native_audio";
      audio_mount.input_system =
          runtime() ? static_cast<rex::input::InputSystem*>(runtime()->input_system()) : nullptr;
      cobalt::native_audio::forzatech_audio_bridge::Install(audio_mount);
    }
    cobalt::fm3_render_test::Start(graphics, &app_context(), window(), [this] {
      cobalt::guest_native::FlushAudioDumpWav();
      cobalt::guest_native::RecordSummary();
    });

    rex::ui::RegisterBind("bind_game_menu", "F6", "Open the in-game settings menu",
                          [this] { ToggleSettingsMenu(); });
    rex::ui::RegisterBind("bind_dual_capture", "F12",
                          "Capture synchronized Xenos vs Native dual-frame comparison", [this] {
                            TriggerDualCapture();
                          });
    // The main menu's PC SETTINGS row (src/menu_hooks.cpp) opens the same
    // menu; it runs on a guest thread, so post it to the UI thread.
    cobalt::menu_hooks::SetSettingsHandler([this] {
      if (!window()) return;
      window()->app_context().CallInUIThreadDeferred([this] {
        if (!host_ui_ || !host_ui_->is_open()) ToggleSettingsMenu();
      });
    });
    // COBALT_SHIFT_SETTINGS_SELF_TEST=<seconds>: open the menu, as F6 would,
    // for scripted screenshots of its pages (Lavender's self test).
    if (const char* delay = std::getenv("COBALT_SHIFT_SETTINGS_SELF_TEST")) {
      const int seconds = std::max(1, std::atoi(delay));
      std::thread([this, seconds] {
        std::this_thread::sleep_for(std::chrono::seconds(seconds));
        if (!window()) return;
        window()->app_context().CallInUIThreadDeferred([this] {
          if (!host_ui_ || !host_ui_->is_open()) ToggleSettingsMenu();
        });
      }).detach();
    }
  }

  void OnShutdown() override {
    cobalt::fm3_render_test::Stop();
    cobalt::guest_native::RecordSummary();
    cobalt::native_audio::forzatech_audio_bridge::Uninstall();
    auto* graphics = runtime() ? runtime()->graphics_system() : nullptr;
    cobalt::native_renderer::forzatech_bridge::Uninstall(graphics);
    cobalt::native_renderer::UninstallShaderCapture(graphics);
    cobalt::native_renderer::UninstallGuestOutputRenderer(graphics);
    rex::ui::UnregisterBind("bind_dual_capture");
    rex::ui::UnregisterBind("bind_game_menu");
    cobalt::menu_hooks::SetSettingsHandler(nullptr);
    // Before the presenter and drawer it uses are torn down.
    host_ui_.reset();
  }

  // Stage 0 renders through ShiftGlue's Xenos (PM4) plugin, rexgpu-fh1,
  // unless --gpu_plugin names another one.
  void OnPreSetup(rex::RuntimeConfig& config) override {
    cobalt::InstallCrashDump({});
    cobalt::fm3_render_test::Configure(config);
    if (config.gpu_plugin.empty()) {
      config.gpu_plugin = "fh1";
    }
    // Loaded here rather than by the SDK just after, so the plugin's settings
    // exist when Cobalt's defaults are set; on failure the SDK loads it again
    // and reports.
    if (!config.graphics) {
      config.graphics = rex::system::LoadGpuPlugin(config.gpu_plugin, REXCVAR_GET(gpu_backend));
    }
    // Cobalt's defaults where the SDK's differ; a value from the config file
    // or the command line wins.
    //
    // spirv_implicit_lod_2d and spirv_fast_pixel_math: the UHD 620's grid went
    // from 14.7 to 17.9 fps with both, and the RTX 4080's image looks the same.
    //
    // spirv_specialize_texture_signs: each fetch's signedness becomes a
    // specialization constant, so the driver folds the per-fetch switch away
    // (the SDK has it on for mobile and macOS only). The UHD 620's Ladera race
    // went from 29.8-31.1 to 37.5 fps; the RTX 4080's image is unchanged. Set
    // below, at the default cap only.
    //
    // FM3 runs its main loop once per guest vblank and takes its time step
    // from the millisecond clock (FM3-QUIRKS Q24), but the SDK fires vblanks
    // at twice the render limit for FH1, which waits for two. At 120 Hz FM3
    // rendered 102 frames a second for a 60 Hz display, 40 % of them never
    // shown. A render limit of 30 gives a 60 Hz vblank: 58 frames a second,
    // every one presented (docs/BASELINE.md). This is a cap; it pins 60 fps
    // until presentation follows the display.
    //
    // The CP writes the ring read pointer back inside long bursts too, and
    // wakes the render thread blocked in FM3's ring-space wait
    // (src/ring_wait.cpp), as Lavender does for FH2.
    //
    // clear_memory_page_state drops every CPU-uploaded page's valid bit at
    // each frame end, so FM3 re-uploaded all of its geometry every frame:
    // about 17 MB and 390 uploads, each ending the open rendering. Write
    // watches already catch the CPU's writes to uploaded pages; off, uploads
    // fall to about 40 KB a frame (docs/BASELINE.md). Lavender sets it too.
    //
    // fh1_untile_predicated_tiling (the SDK's default on Linux and macOS
    // only) draws FM3's predicated-tiling race scene once instead of once a
    // tile: 1,975 -> 1,502 draws a frame on the grid, about 7 % less CPU a
    // frame uncapped on the 5800X (250 -> 256-265 fps), the same image, and
    // the whole HUD at 960x540. The menus and garage tile at 4X and draw a
    // depth-only reset per tile; the SDK runs those in their tiles' rows.
    //
    // fh1_readback_resolve_sizes: images FM3's CPU code reads right after
    // rendering them, which stay on the GPU otherwise. At a track load, four
    // 32x512 road strips that it compresses to DXT1 and composes into the
    // road's detail image (FM3-QUIRKS Q18; stale, Ladera's asphalt showed
    // blocky bands, #25). When a car changes, its 512x256 picture and
    // 256x128 thumbnail, which it copies into the car's saved images.
    // FM3-ReGPU writes the same ones back at once (src/gpu_host.cpp). Each
    // readback waits for the GPU, and Ladera renders its 128 strips again
    // all race (one every other frame), which the CPU doesn't read: from
    // 29.8 to 27 fps on the UHD 620. fh1_readback_resolve_quiet_frames reads
    // an address back only after 600 frames without a resolve to it, so the
    // load's burst is read and the race's re-renders (about every 256
    // frames each) aren't.
    //
    // fh1_readback_enclosing_sizes: a car's livery (2048x2048 for close-ups,
    // 1024x1024 for racing, 8888), built on the GPU when a car with vinyls
    // loads, then compressed to DXT by the CPU from memory. Its strips and
    // vinyl regions are resolved into tile positions inside the image, so
    // the image's own resolve declares its range and every resolve into it is
    // read back too (FM3-ReGPU's livery writeback, issue B2). An image of
    // those sizes rendered again every frame is a render target, skipped.
    // swap_post_effect_scene_only: FXAA on the scene alone needs a pre-HUD
    // copy of the scene that ShiftGlue takes for FH1 and FH2 only; without it
    // the SDK skips FXAA every frame, so on FM3 it covers the HUD too.
    // host_present_fps_limit: the presenter's own cap (60 by default) held
    // a 120 fps game to 60 presents on a 120 Hz display; the frame limit
    // paces the game, so the presenter shows each real frame once
    // (pinyon_shift_fh1_source_presentation), as Lavender and Pinyon do.
    //
    // present_render_pass_clear (Windows): the presenter clears the swapchain
    // image with vkCmdClearAttachments in the pass instead of a CLEAR load
    // op. On an Optimus laptop (blindvac: NVIDIA 930MX, driver 511.69, beside
    // the UHD 620 that drives the display) the NVIDIA driver read a null
    // pointer in vkCmdBeginRenderPass of that pass on the first frame, every
    // time; auto selection prefers the discrete GPU, so the game crashed at
    // startup unless --vulkan_device picked the UHD 620. A desktop GPU clears
    // either way at the same cost (docs/BASELINE.md).
#ifdef _WIN32
    if (rex::cvar::GetFlagSource("present_render_pass_clear") == rex::cvar::Source::kDefault) {
      rex::cvar::SetFlagByName("present_render_pass_clear", "false");
    }
#endif
#if defined(__ANDROID__)
    // Wave 5B Android 60 fps hardware defaults: Native ForzaTech Stage 4,
    // 1080p SGSR 2 @ 75% render scale, Medium quality preset, 60 fps cap.
    {
      namespace c8 = cobalt::native_renderer::forzatech_bridge::fm3_c8_promotion;
      constexpr auto kAndroid = c8::GetFm3PlatformDefaults(true);
      for (const auto& [name, value] : {
               std::pair{"cobalt_native_renderer", std::string(kAndroid.native_renderer)},
               std::pair{"cobalt_native_renderer_bypass_stage",
                         std::to_string(kAndroid.bypass_stage)},
               std::pair{"cobalt_native_renderer_quality",
                         std::to_string(kAndroid.quality_preset)},
               std::pair{"cobalt_native_renderer_msaa", std::to_string(kAndroid.msaa)},
               std::pair{"cobalt_native_renderer_shadow_size",
                         std::to_string(kAndroid.shadow_size)},
               std::pair{"cobalt_native_renderer_shadow_cascades",
                         std::to_string(kAndroid.shadow_cascades)},
               std::pair{"cobalt_native_anisotropy", std::to_string(kAndroid.anisotropy)},
               std::pair{"cobalt_native_target_width", std::to_string(kAndroid.target_width)},
               std::pair{"cobalt_native_target_height", std::to_string(kAndroid.target_height)},
               std::pair{"cobalt_native_render_scale_pct",
                         std::to_string(kAndroid.render_scale_pct)},
               std::pair{"present_effect", std::string(kAndroid.upscaler)},
               std::pair{"cobalt_frontend_fps", std::to_string(kAndroid.frontend_fps)},
               std::pair{"cobalt_native_fmv", std::string(kAndroid.native_fmv ? "true" : "false")},
           }) {
        if (rex::cvar::GetFlagSource(name) == rex::cvar::Source::kDefault) {
          rex::cvar::SetFlagByName(name, value);
        }
      }
    }
#endif
    for (const auto& [name, value] : {std::pair{"pinyon_shift_fh1_render_fps_limit", "30"},
                                      std::pair{"gpu_read_pointer_publish_dwords", "1024"},
                                      std::pair{"clear_memory_page_state", "false"},
                                      std::pair{"spirv_implicit_lod_2d", "true"},
                                      std::pair{"spirv_fast_pixel_math", "true"},
                                      std::pair{"fh1_untile_predicated_tiling", "true"},
                                      std::pair{"fh1_readback_resolve_sizes",
                                                cobalt::native_renderer::forzatech_bridge::
                                                    fm3_c8_promotion::kDefaultReadbackResolveSizes},
                                      std::pair{"fh1_readback_resolve_quiet_frames", "600"},
                                      std::pair{"fh1_readback_enclosing_sizes",
                                                cobalt::native_renderer::forzatech_bridge::
                                                    fm3_c8_promotion::kDefaultReadbackEnclosingSizes},
                                      std::pair{"swap_post_effect_scene_only", "false"},
                                      std::pair{"pinyon_shift_fh1_source_presentation", "true"},
                                      std::pair{"host_present_fps_limit", "0"},
                                      // FM3 sizes the sun glare from the occlusion query's
                                      // sample count. Its queries take the SDK's fallback
                                      // answer (host queries drop out), and the default
                                      // 1000 drew the glare over half the screen; 300 is a
                                      // moderate glare (picked by eye on a paused sun view).
                                      std::pair{"query_occlusion_fake_sample_count", "300"},
                                      // The temporal upscalers and frame generation read
                                      // the scene without FM3's HUD: FM3 draws the HUD
                                      // first and puts the scene under it with pixel
                                      // shader 8F98F16E32A856BA, so ShiftGlue copies the
                                      // HUD layer before that draw and takes it back off
                                      // the frame (fh1_native_executor.cpp). Only runs
                                      // while something reads it.
                                      std::pair{"fh1_hud_pass", "fm3"},
                                      std::pair{"fh1_hud_scene_pixel_shader",
                                                "8F98F16E32A856BA"},
                                      // FM3's crowd (vertex shader 46E284BFDE965B1E)
                                      // keeps the camera's view-projection in c0-c3 and
                                      // places each spectator with c6-c9, so taken as an
                                      // object matrix it gave the stands the road's
                                      // motion turned around. It stands still: the
                                      // camera's motion is right for it.
                                      std::pair{"fh1_object_motion_skip_vertex_shaders",
                                                "46E284BFDE965B1E"}}) {
      if (rex::cvar::GetFlagSource(name) == rex::cvar::Source::kDefault) {
        rex::cvar::SetFlagByName(name, value);
      }
    }
    // The low-end preset (cobalt_low_end). Pixel shader 8FEC358DC5728647 is
    // a terrain detail layer (grass flowers, rock shading, flag cloth) drawn
    // with alpha to coverage, which the SDK emulates with a kill in the
    // shader, so the UHD 620 shades every covered pixel with no early depth
    // test: a third of its frame. Skipping it took the grid from 17.9 to
    // 30.5 fps there. A positive mip LOD bias gained nothing and turns the
    // road pink. The SDK forces 4x anisotropic filtering; the game's own
    // setting (-1) saved 7 % of the UHD 620's frame. FM3-ReGPU's cuts
    // (src/render_rates.cpp): car shadows, reflections and the mirror every
    // other frame and distant AI cars at detail level 3 took the UHD 620's
    // grid from 30.3 to 31.5 fps, with p95 frames from 34-48 to 33.9 ms.
    // The scene at 960x540 (src/scene_size.cpp, presenter upscale) took it
    // from 32.4 to 38.9-39.4 fps with the whole HUD (docs/BASELINE.md).
    // In the Season Play race at Ladera, 800x450 ran 41.3 fps against
    // 37.7-38.3 at 960x540, with the whole HUD; --cobalt_scene_size=960x540
    // is sharper.
    // The game's own MSAA (2x on the race scene), off in the SDK by default:
    // with one sample a pixel FM3's edges stair-step at any resolution
    // scale, and at 2x stretched to a 4K display they crawl. On an RTX 4080
    // at 2x it stays at the 60 fps cap. The MSAA row turns it off; the
    // low-end preset keeps it off.
    if (!REXCVAR_GET(cobalt_low_end) &&
        rex::cvar::GetFlagSource("fh1_msaa_single_sample") == rex::cvar::Source::kDefault) {
      rex::cvar::SetFlagByName("fh1_msaa_single_sample", "false");
    }
    if (REXCVAR_GET(cobalt_low_end)) {
      for (const auto& [name, value] :
           {std::pair{"fh1_skip_pixel_shaders", "8FEC358DC5728647"},
            std::pair{"anisotropic_override", "-1"},
            std::pair{"cobalt_shadow_rate", "2"},
            std::pair{"cobalt_reflect_rate", "2"},
            std::pair{"cobalt_mirror_rate", "2"},
            std::pair{"cobalt_far_car_lod", "3"},
            std::pair{"cobalt_max_car_detail", "false"},
            std::pair{"cobalt_scene_size", "800x450"}}) {
        if (rex::cvar::GetFlagSource(name) == rex::cvar::Source::kDefault) {
          rex::cvar::SetFlagByName(name, value);
        }
      }
    }
    // gpu_record_thread (split the GPU commands thread: decoding on one,
    // register writes and draw recording on the other) stays off. It took the
    // uncapped grid from about 215 to 282 fps on the 5800X and was turned on
    // above the default cap, but it presents half-built frames: the main
    // menu's car scene loses its sky (flat grey), car panels and menu text
    // for a frame or a few, every second or so. Over 12 s on the menu it gave
    // 35 such frames at a 60 fps cap and 17 at 144, and none with it off
    // (desktop captures, 2026-11-19). --gpu_record_thread=true still turns it
    // on, for measuring.
    // Texture signs as specialization constants at the default cap (or
    // low-end) only: they help a GPU-bound machine, but each draw then picks
    // a pipeline variant, which costs a CPU-bound one (multivac uncapped:
    // 293 -> 215 fps, 13.8 -> 18.5 ms CPU a frame).
    if (rex::cvar::GetFlagSource("spirv_specialize_texture_signs") ==
        rex::cvar::Source::kDefault) {
      int render_limit = 30;
      try {
        render_limit = std::stoi(rex::cvar::GetFlagByName("pinyon_shift_fh1_render_fps_limit"));
      } catch (...) {
      }
      if (REXCVAR_GET(cobalt_low_end) || (render_limit > 0 && render_limit <= 30)) {
        rex::cvar::SetFlagByName("spirv_specialize_texture_signs", "true");
      }
    }
  }

  // FM3 streams replays to cache: (FM3-QUIRKS Q8).
  // The scripted pad is added before any guest thread polls input.
  void OnPreLaunchModule() override {
    cobalt::InstallCrashDump(user_data_root());
    cobalt::MountUtilityDrive(runtime(), user_data_root());
    cobalt::InstallDisc2Content(runtime(), game_data_root());
    cobalt::InstallPadScript(
        static_cast<rex::input::InputSystem*>(runtime()->input_system()));
    cobalt::race_intro::SetInput(
        static_cast<rex::input::InputSystem*>(runtime()->input_system()));
  }

  // The image is in memory and no guest code has run: the scene size (#23)
  // edits its static tiling records here, and guest_native verifies all
  // replaced guest function code hashes against the loaded XEX.
  void OnPostLoadXexImage() override {
    cobalt::ApplySceneSize();
    if (runtime() && runtime()->memory()) {
      cobalt::guest_native::CheckAllGuestCode(runtime()->memory()->virtual_membase());
    }
  }

  // --perf_log_csv=<path> writes one row of the SDK's counters per frame;
  // the SDK leaves opening it to the app.
  void OnPostInitLogging() override {
    const std::string perf_csv = rex::cvar::GetFlagByName("perf_log_csv");
    if (!perf_csv.empty()) {
      rex::perf::SetCsvLogPath(perf_csv);
    }
  }

 private:
  rex::ui::Presenter* presenter() const {
    auto* graphics = runtime() ? runtime()->graphics_system() : nullptr;
    return graphics ? graphics->presenter() : nullptr;
  }

  void TriggerDualCapture() {
    std::string reason;
    if (!cobalt::native_renderer::forzatech_bridge::BeginDualCapture(&reason)) {
      REXLOG_WARN("F12 DualCapture skipped: {}", reason);
      return;
    }
    std::thread([this]() {
      cobalt::native_renderer::forzatech_bridge::DualCaptureMeta meta{};
      if (cobalt::native_renderer::forzatech_bridge::WaitForDualCaptureReady(meta, 5000u)) {
        REXLOG_INFO("F12 DualCapture ready: frame={} world={} car={} {}x{}",
                    meta.frame_seq, meta.world_name, meta.car_media_name, meta.width, meta.height);
        if (auto* p = presenter()) {
          rex::ui::RawImage img;
          if (p->CaptureGuestOutput(img) && img.width > 0 && img.height > 0) {
            std::error_code ec;
            const auto out_dir = user_data_root() / "captures";
            std::filesystem::create_directories(out_dir, ec);
            const auto out_path =
                out_dir / ("dual_f" + std::to_string(meta.frame_seq) + ".ppm");
            std::ofstream ofs(out_path, std::ios::binary | std::ios::trunc);
            ofs << "P6\n" << img.width << ' ' << img.height << "\n255\n";
            for (uint32_t y = 0; y < img.height; ++y) {
              const uint8_t* row = img.data.data() + size_t(y) * img.stride;
              for (uint32_t x = 0; x < img.width; ++x) {
                ofs.write(reinterpret_cast<const char*>(row + size_t(x) * 4u), 3);
              }
            }
            REXLOG_INFO("F12 DualCapture saved: {}", out_path.string());
          }
        }
      } else {
        REXLOG_WARN("F12 DualCapture timed out waiting for synchronized frame");
      }
      cobalt::native_renderer::forzatech_bridge::EndDualCapture();
    }).detach();
  }

  void ToggleSettingsMenu() {
    if (host_ui_ && host_ui_->is_open()) {
      host_ui_->Close();
      return;
    }
    if (!host_config_) return;
    if (!host_ui_) {
      if (!presenter() || !immediate_drawer() || !window()) {
        REXLOG_WARN("Host UI: presentation is not ready");
        return;
      }
      host_ui_ = std::make_unique<cobalt::hostui::HostUi>(
          *this, *presenter(), *immediate_drawer(), *window(),
          static_cast<rex::input::InputSystem*>(runtime()->input_system()), game_data_root());
    }
    cobalt::ui::SettingsServices services;
    services.draw_resolution_scale = [this]() -> uint32_t {
      auto* graphics = runtime() ? runtime()->graphics_system() : nullptr;
      return graphics ? graphics->draw_resolution_scale() : 0;
    };
    services.output_size = [this]() -> std::optional<std::pair<uint32_t, uint32_t>> {
      const uint32_t width = window() ? window()->GetActualPhysicalWidth() : 0;
      const uint32_t height = window() ? window()->GetActualPhysicalHeight() : 0;
      if (!width || !height) return std::nullopt;
      if (rex::cvar::GetFlagByName("present_letterbox") != "true") return std::pair{width, height};
      return uint64_t(width) * 9 > uint64_t(height) * 16 ? std::pair{height * 16 / 9, height}
                                                         : std::pair{width, width * 9 / 16};
    };
    services.upscalers = [this]() -> std::vector<rex::ui::UpscalerInfo> {
      auto* graphics = runtime() ? runtime()->graphics_system() : nullptr;
      auto* presenter = graphics ? graphics->presenter() : nullptr;
      return presenter ? presenter->GetUpscalers() : rex::ui::GetSpatialUpscalerInfos();
    };
    services.frame_generators = [this]() -> std::vector<rex::ui::UpscalerInfo> {
      auto* graphics = runtime() ? runtime()->graphics_system() : nullptr;
      auto* presenter = graphics ? graphics->presenter() : nullptr;
      return presenter ? presenter->GetFrameGenerators() : std::vector<rex::ui::UpscalerInfo>{};
    };
    // A programmatic close skips the close-request handling; run it first,
    // as the close button does.
    services.quit = [this] {
      app_context().CallInUIThread([this] {
        if (window() && OnWindowCloseRequested()) window()->RequestClose();
      });
    };
    host_ui_->Open(cobalt::ui::CreateSettingsMenu(*host_ui_, *host_config_, std::move(services)));
  }

  std::unique_ptr<cobalt::config::HostConfig> host_config_;
  std::unique_ptr<cobalt::hostui::HostUi> host_ui_;
};
