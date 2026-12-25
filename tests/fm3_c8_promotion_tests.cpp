#include "native_renderer/forzatech_bridge/fm3_c8_promotion.h"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace {

using namespace cobalt::native_renderer::forzatech_bridge::fm3_c8_promotion;

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      return false;                                                        \
    }                                                                      \
  } while (0)

// Positive + NC-C8-1: FM3 Stage 4 PM4 IB fast-skip readback exemption sizes MUST include
// 512x288 (CDigitalGauge), 32x512 (road strips), 512x256, 256x128, and 2048x2048/1024x1024.
bool TestReadbackExemptionsAndNC1() {
  CHECK(ValidateFm3ReadbackExemptions(kDefaultReadbackResolveSizes,
                                      kDefaultReadbackEnclosingSizes));
  // NC-C8-1a: Dropping 512x288 (DigitalGaugeTexture) MUST fail loudly!
  CHECK(!ValidateFm3ReadbackExemptions("32x512,512x256,256x128", kDefaultReadbackEnclosingSizes));
  // NC-C8-1b: Dropping 2048x2048 (car livery vinyl writeback) MUST fail loudly!
  CHECK(!ValidateFm3ReadbackExemptions(kDefaultReadbackResolveSizes, "1024x1024"));
  // NC-C8-1c: Dropping 32x512 (road detail strip) MUST fail loudly!
  CHECK(!ValidateFm3ReadbackExemptions("512x256,256x128,512x288", kDefaultReadbackEnclosingSizes));
  return true;
}

// Positive + NC-C8-2: 300ms graphics preset debouncer collapses rapid stepping and only applies
// after 300ms quiet window (zero multi-second preset freezes!).
bool TestGraphicsPresetDebouncerAndNC2() {
  GraphicsPresetDebouncer db{};
  constexpr uint64_t kMs = 1'000'000ull;

  // Initial state applies immediately at t=0.
  CHECK(db.ShouldApply(0xAAA1u, 0u));
  db.MarkApplied(0xAAA1u);

  // Same hash -> never reapplies.
  CHECK(!db.ShouldApply(0xAAA1u, 500u * kMs));

  // Rapid stepping across presets at t=1000ms, 1100ms, 1200ms -> MUST NOT apply!
  CHECK(!db.ShouldApply(0xBBB2u, 1000u * kMs));
  CHECK(!db.ShouldApply(0xCCC3u, 1100u * kMs));
  CHECK(!db.ShouldApply(0xDDD4u, 1200u * kMs));
  // NC-C8-2: At 299ms after last change (1499ms), still MUST NOT apply!
  CHECK(!db.ShouldApply(0xDDD4u, 1499u * kMs));
  // At exactly 300ms (1500ms), applies cleanly!
  CHECK(db.ShouldApply(0xDDD4u, 1500u * kMs));
  db.MarkApplied(0xDDD4u);
  CHECK(!db.ShouldApply(0xDDD4u, 2000u * kMs));
  return true;
}

// Positive + NC-C8-4: HardwareProfile classification & upscaler/FG capability detection.
bool TestHardwareProfileAndFmvPipelineCacheNC4() {
  // High-end RTX desktop with DLSS + FSR3 + MVFG + LSFG
  Fm3HardwareCapabilityInput hi{};
  hi.device_name = "NVIDIA GeForce RTX 4080";
  hi.vram_bytes = 16ull * 1024ull * 1024ull * 1024ull;
  hi.is_discrete = true;
  hi.available_upscalers = {"dlss", "fsr3", "fsr2", "fsr", "sgsr2"};
  hi.available_frame_generators = {"dlss", "fsr3", "mvfg", "lsfg"};
  const auto p_hi = DetectFm3HardwareProfile(hi);
  CHECK(p_hi.tier == Fm3HardwareTier::kHighDesktop);
  CHECK(p_hi.recommended_quality_preset == 4u);
  CHECK(p_hi.recommended_upscaler == "dlss");
  CHECK(p_hi.supported_upscalers.size() == 5u);
  CHECK(p_hi.supported_frame_generators.size() == 4u);

  // NC-C8-4: Integrated GPU without DLSS MUST NOT recommend DLSS!
  Fm3HardwareCapabilityInput igpu{};
  igpu.device_name = "Intel UHD 620";
  igpu.vram_bytes = 2ull * 1024ull * 1024ull * 1024ull;
  igpu.is_discrete = false;
  igpu.available_upscalers = {"xess", "fsr2", "fsr"};
  const auto p_igpu = DetectFm3HardwareProfile(igpu);
  CHECK(p_igpu.tier == Fm3HardwareTier::kIntegratedLow);
  CHECK(p_igpu.recommended_upscaler == "xess");
  CHECK(p_igpu.recommended_upscaler != "dlss");

  // Mobile 60fps tier recommends SGSR2 when available.
  Fm3HardwareCapabilityInput mob{};
  mob.is_mobile = true;
  mob.available_upscalers = {"sgsr2", "gsr", "fsr"};
  const auto p_mob = DetectFm3HardwareProfile(mob);
  CHECK(p_mob.tier == Fm3HardwareTier::kMobile60);
  CHECK(p_mob.recommended_upscaler == "sgsr2");

  // Warm VkPipelineCache path & WMV9 VFS path normalization.
  CHECK(BuildFm3PipelineCachePath({}).empty());
  const auto pcache = BuildFm3PipelineCachePath("C:/cache/native_render");
  CHECK(pcache.filename() == "shift_forzatech_pipelines.bin");

  CHECK(NormalizeFm3FmvVfsPath("game:\\Media\\Videos\\FM3_Intro.wmv") ==
        "Media/Videos/FM3_Intro.wmv");
  CHECK(NormalizeFm3FmvVfsPath("d:\\Media\\Tracks\\CrownJewel\\bin.zip").empty());
  return true;
}

// Positive + NC-C8-5: Guest audio update pacing MUST keep CAudioManagerDeferred (Idx==2/3)
// strictly at interval == 1 so FMOD EventSystem::update() / XMA ring buffers never starve!
bool TestAudioUpdatePacingNC5() {
  CHECK(ComputeFm3AudioUpdateInterval(/*cmd_idx=*/0u, /*native_audio_active=*/true, 2u, 0.016) ==
        4u);
  CHECK(ComputeFm3AudioUpdateInterval(/*cmd_idx=*/1u, /*native_audio_active=*/true, 2u, 0.016) ==
        1u);
  CHECK(ComputeFm3AudioUpdateInterval(/*cmd_idx=*/2u, /*native_audio_active=*/true, 2u, 0.016) ==
        1u);
  CHECK(ComputeFm3AudioUpdateInterval(/*cmd_idx=*/2u, /*native_audio_active=*/true, 8u, 0.016) ==
        1u);
  CHECK(ComputeFm3AudioUpdateInterval(/*cmd_idx=*/3u, /*native_audio_active=*/true, 8u, 0.016) ==
        1u);
  // Even when native audio is off, CAudioManagerDeferred (Idx 2/3) stays at 1.
  CHECK(ComputeFm3AudioUpdateInterval(/*cmd_idx=*/2u, /*native_audio_active=*/false, 4u, 0.016) ==
        1u);
  return true;
}

// Wave R2-3 (NC-C8-8): Dynamic Stage 4 readback exemption gating unlocks command_processor.cpp
// stage4_full_skip in steady non-cockpit driving (>=60 frames post-track-load) while ALWAYS
// preserving readback exemptions in menus/showroom/pause, cockpit view, and initial track load.
bool TestDynamicReadbackExemptionGatingNC8() {
  // Steady pure Stage 4 chase/bumper/hood driving (>= 60 frames) -> clear exemptions!
  CHECK(!ShouldEnableFm3ReadbackExemptions(/*full_stage4=*/true, /*cockpit=*/false,
                                           kStage4ReadbackClearDelayFrames));
  CHECK(!ShouldEnableFm3ReadbackExemptions(/*full_stage4=*/true, /*cockpit=*/false, 500u));

  // NC-C8-8a: Cockpit view MUST keep readback exemptions enabled for live 512x288 DigitalGauge!
  CHECK(ShouldEnableFm3ReadbackExemptions(/*full_stage4=*/true, /*cockpit=*/true, 500u));

  // NC-C8-8b: First 59 frames after track load MUST keep exemptions enabled for road strips/liveries!
  CHECK(ShouldEnableFm3ReadbackExemptions(/*full_stage4=*/true, /*cockpit=*/false, 0u));
  CHECK(ShouldEnableFm3ReadbackExemptions(/*full_stage4=*/true, /*cockpit=*/false, 59u));

  // NC-C8-8c: Non-Stage4 (menus, pause, rewind, showroom, compare=3) MUST keep exemptions enabled!
  CHECK(ShouldEnableFm3ReadbackExemptions(/*full_stage4=*/false, /*cockpit=*/false, 500u));
  return true;
}

// Wave R2-4 (NC-C8-9): Borrowed Vulkan device feature forwarding MUST preserve GPU_DRIVEN +
// DRAW_INDIRECT_COUNT when reported by VulkanCommandProcessor, and MUST NOT advertise them when
// unsupported by the device.
bool TestBorrowedVkFeatureForwardingNC9() {
  const uint32_t full_dev = kShiftVkFeatSamplerAnisotropy | kShiftVkFeatBcCompression |
                            kShiftVkFeatDepthClamp | kShiftVkFeatGpuDriven |
                            kShiftVkFeatDrawIndirectCount;
  CHECK(ResolveFm3BorrowedVkFeatures(full_dev) == full_dev);

  // NC-C8-9a: Device lacking GPU_DRIVEN must NOT advertise DRAW_INDIRECT_COUNT!
  const uint32_t bad_dev =
      kShiftVkFeatSamplerAnisotropy | kShiftVkFeatBcCompression | kShiftVkFeatDrawIndirectCount;
  const uint32_t resolved_bad = ResolveFm3BorrowedVkFeatures(bad_dev);
  CHECK((resolved_bad & kShiftVkFeatGpuDriven) == 0u);
  CHECK((resolved_bad & kShiftVkFeatDrawIndirectCount) == 0u);

  // NC-C8-9b: Legacy zero feature mask falls back only to base features (never fabricates GPU_DRIVEN).
  const uint32_t resolved_zero = ResolveFm3BorrowedVkFeatures(0u);
  CHECK((resolved_zero & kShiftVkFeatGpuDriven) == 0u);
  CHECK((resolved_zero & kShiftVkFeatDrawIndirectCount) == 0u);

#if defined(COBALT_BRIDGE_CPP_PATH)
  std::ifstream ifs(COBALT_BRIDGE_CPP_PATH);
  std::ostringstream ss;
  ss << ifs.rdbuf();
  const std::string bridge_src = ss.str();
  CHECK(bridge_src.find("ResolveFm3BorrowedVkFeatures(vk_info_.enabled_feature_bits)") !=
        std::string::npos);
#endif
  return true;
}

// NC-C8-3: Verify promoted defaults ("native", bypass stage 4, native_fmv=true), pipeline_cache_path,
// fmv_open_vfs, and readback exemptions are wired in live source files!
bool TestNC3_PromotedSourceContracts() {
#if defined(COBALT_BRIDGE_CPP_PATH) && defined(COBALT_APP_H_PATH)
  auto read_all = [](const char* path) -> std::string {
    std::ifstream ifs(path);
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
  };
  const std::string bridge_src = read_all(COBALT_BRIDGE_CPP_PATH);
  CHECK(!bridge_src.empty());
  CHECK(bridge_src.find("cobalt_native_renderer, \"native\"") != std::string::npos);
  CHECK(bridge_src.find("cobalt_native_renderer_bypass_stage, 4") != std::string::npos);
  CHECK(bridge_src.find("cobalt_native_fmv, true") != std::string::npos);
  CHECK(bridge_src.find("vk_desc.pipeline_cache_path") != std::string::npos);
  CHECK(bridge_src.find("api_.fmv_open_vfs") != std::string::npos);
  CHECK(bridge_src.find("RegisterDebugOverlaySection(\"shift_native\"") != std::string::npos);

  const std::string app_src = read_all(COBALT_APP_H_PATH);
  CHECK(!app_src.empty());
  CHECK(app_src.find("kDefaultReadbackResolveSizes") != std::string::npos);
  CHECK(app_src.find("kDefaultReadbackEnclosingSizes") != std::string::npos);
  CHECK(app_src.find("mount.cache_dir") != std::string::npos);
#endif
  return true;
}

// NC-C8-6: Wave 5B Android 60 fps defaults (1080p SGSR2 75% + 300ms debounce) & Disc 2 mount order.
bool TestAndroidDefaultsAndDisc2NC6() {
  const auto android_d = GetFm3PlatformDefaults(/*is_android=*/true);
  CHECK(ValidateFm3AndroidDefaults(android_d));

  // Negative controls: altering SGSR2 scale, upscaler, or debounce MUST fail!
  auto bad_scale = android_d;
  bad_scale.render_scale_pct = 100u;
  CHECK(!ValidateFm3AndroidDefaults(bad_scale));

  auto bad_up = android_d;
  bad_up.upscaler = "bilinear";
  CHECK(!ValidateFm3AndroidDefaults(bad_up));

  auto bad_fps = android_d;
  bad_fps.render_fps_limit = 15u;
  CHECK(!ValidateFm3AndroidDefaults(bad_fps));

  // Desktop defaults stay Retail Pure (preset 4, 100% scale).
  const auto desktop_d = GetFm3PlatformDefaults(/*is_android=*/false);
  CHECK(desktop_d.quality_preset == 4u);
  CHECK(desktop_d.render_scale_pct == 100u);

  // Disc 2 candidate resolution prefers unpacked Marketplace 4D53084D/00000002 before disc2-raw.
  const auto cands = BuildFm3Disc2Candidates("/sdcard/Android/data/studio.deimos.cobaltshift/files/game/disc", "", "");
  CHECK(cands.size() == 2u);
  CHECK(cands[0].generic_string().find("content/0000000000000000/4D53084D/00000002") != std::string::npos);
  CHECK(cands[1].generic_string().find("disc2-raw") != std::string::npos);

#if defined(COBALT_BRIDGE_CPP_PATH) && defined(COBALT_APP_H_PATH)
  auto read_all = [](const char* path) -> std::string {
    std::ifstream ifs(path);
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
  };
  const std::string bridge_src = read_all(COBALT_BRIDGE_CPP_PATH);
  // Bare soname "libshift_forzatech_render.so" must NOT be rejected by filesystem::exists()!
  CHECK(bridge_src.find("if (path.is_absolute() && !std::filesystem::exists(path, ec)) continue;") !=
        std::string::npos);
  const std::string app_src = read_all(COBALT_APP_H_PATH);
  CHECK(app_src.find("#if defined(__ANDROID__)") != std::string::npos);
  CHECK(app_src.find("GetFm3PlatformDefaults(true)") != std::string::npos);
#endif
  return true;
}

// NC-C8-7: Separate Stage 4 HUD overlay (SGSR 2 / temporal upscaler / FG) MUST NOT set
// skip_hud_composite=true, otherwise IssueSwap drops out.native_hud_view compositing!
bool TestSeparateHudCompositePolicyNC7() {
  // Separate HUD overlay during normal SGSR2 driving -> MUST composite (skip == false)!
  CHECK(!ComputeFm3SkipHudComposite(/*host_ui_open=*/false, /*draw_native_hud=*/true,
                                    /*separate_hud_overlay=*/true, /*compare_mode=*/0u));
  // Host F6 settings menu open -> MUST skip HUD composite!
  CHECK(ComputeFm3SkipHudComposite(/*host_ui_open=*/true, /*draw_native_hud=*/true,
                                   /*separate_hud_overlay=*/true, /*compare_mode=*/0u));
  // Baked native HUD without separate overlay -> MUST skip Xenos hud_trans_view!
  CHECK(ComputeFm3SkipHudComposite(/*host_ui_open=*/false, /*draw_native_hud=*/true,
                                   /*separate_hud_overlay=*/false, /*compare_mode=*/0u));
  // Stage 3 (draw_native_hud=false) -> MUST NOT skip Xenos hud_trans_view!
  CHECK(!ComputeFm3SkipHudComposite(/*host_ui_open=*/false, /*draw_native_hud=*/false,
                                    /*separate_hud_overlay=*/false, /*compare_mode=*/0u));
  return true;
}

}  // namespace

int main() {
  if (!TestReadbackExemptionsAndNC1()) return 1;
  if (!TestGraphicsPresetDebouncerAndNC2()) return 2;
  if (!TestHardwareProfileAndFmvPipelineCacheNC4()) return 3;
  if (!TestAudioUpdatePacingNC5()) return 4;
  if (!TestNC3_PromotedSourceContracts()) return 5;
  if (!TestAndroidDefaultsAndDisc2NC6()) return 6;
  if (!TestSeparateHudCompositePolicyNC7()) return 7;
  if (!TestDynamicReadbackExemptionGatingNC8()) return 8;
  if (!TestBorrowedVkFeatureForwardingNC9()) return 9;
  std::printf("fm3_c8_promotion_tests: PASS (9/9 incl. NC-C8-1..9)\n");
  return 0;
}
