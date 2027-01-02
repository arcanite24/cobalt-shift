#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace cobalt::native_renderer::forzatech_bridge::fm3_c8_promotion {

// Promoted Wave 5A Slice C8-Win desktop defaults for FM3 Ultimate Collection (v0.0.0.8).
inline constexpr const char* kDefaultNativeRenderer = "native";
inline constexpr uint32_t kDefaultBypassStage = 4u;
inline constexpr uint32_t kDefaultQualityPreset = 4u;  // Retail Pure
inline constexpr bool kDefaultNativeFmv = true;
inline constexpr uint64_t kGraphicsDebounceNs = 300'000'000ull;  // 300 ms preset debounce

// Promoted Wave 5B Android 60 fps hardware preset defaults (1080p SGSR2 75% + 300ms debounce).
inline constexpr uint32_t kAndroidDefaultQualityPreset = 1u;  // Medium (mobile 60 fps)
inline constexpr uint32_t kAndroidDefaultMsaa = 1u;           // Managed by SGSR 2 temporal AA
inline constexpr uint32_t kAndroidDefaultShadowSize = 1024u;
inline constexpr uint32_t kAndroidDefaultShadowCascades = 2u;
inline constexpr uint32_t kAndroidDefaultAnisotropy = 4u;
inline constexpr uint32_t kAndroidDefaultTargetWidth = 1920u;
inline constexpr uint32_t kAndroidDefaultTargetHeight = 1080u;
inline constexpr uint32_t kAndroidDefaultRenderScalePct = 75u;  // 1080p SGSR2 75% (1440x810 -> 1080p)
inline constexpr const char* kAndroidDefaultUpscaler = "sgsr2";
inline constexpr uint32_t kAndroidDefaultRenderFpsLimit = 30u;  // FM3 2x vblank -> 60 fps
inline constexpr uint32_t kAndroidDefaultFrontendFps = 60u;
inline constexpr uint64_t kAndroidDefaultDebounceNs = kGraphicsDebounceNs;

struct Fm3PlatformDefaults {
  const char* native_renderer = kDefaultNativeRenderer;
  uint32_t bypass_stage = kDefaultBypassStage;
  uint32_t quality_preset = kDefaultQualityPreset;
  uint32_t msaa = 4u;
  uint32_t shadow_size = 2048u;
  uint32_t shadow_cascades = 3u;
  uint32_t anisotropy = 16u;
  uint32_t target_width = 0u;
  uint32_t target_height = 0u;
  uint32_t render_scale_pct = 100u;
  const char* upscaler = "bilinear";
  uint32_t render_fps_limit = 30u;
  uint32_t frontend_fps = 120u;
  bool native_fmv = kDefaultNativeFmv;
  uint64_t preset_debounce_ns = kGraphicsDebounceNs;
};

inline constexpr Fm3PlatformDefaults GetFm3PlatformDefaults(bool is_android) {
  Fm3PlatformDefaults d{};
  if (is_android) {
    d.quality_preset = kAndroidDefaultQualityPreset;
    d.msaa = kAndroidDefaultMsaa;
    d.shadow_size = kAndroidDefaultShadowSize;
    d.shadow_cascades = kAndroidDefaultShadowCascades;
    d.anisotropy = kAndroidDefaultAnisotropy;
    d.target_width = kAndroidDefaultTargetWidth;
    d.target_height = kAndroidDefaultTargetHeight;
    d.render_scale_pct = kAndroidDefaultRenderScalePct;
    d.upscaler = kAndroidDefaultUpscaler;
    d.render_fps_limit = kAndroidDefaultRenderFpsLimit;
    d.frontend_fps = kAndroidDefaultFrontendFps;
    d.preset_debounce_ns = kAndroidDefaultDebounceNs;
  }
  return d;
}

inline bool ValidateFm3AndroidDefaults(const Fm3PlatformDefaults& d) {
  return std::string_view(d.native_renderer) == "native" &&
         d.bypass_stage == 4u &&
         d.quality_preset == kAndroidDefaultQualityPreset &&
         d.msaa == 1u &&
         d.shadow_size == 1024u &&
         d.shadow_cascades == 2u &&
         d.target_width == 1920u &&
         d.target_height == 1080u &&
         d.render_scale_pct == 75u &&
         std::string_view(d.upscaler) == "sgsr2" &&
         d.render_fps_limit == 30u &&
         d.frontend_fps == 60u &&
         d.native_fmv &&
         d.preset_debounce_ns == kGraphicsDebounceNs;
}

// Pure HUD composite skip policy for ShiftGlue IssueSwap (command_processor.cpp):
//   - Always skip when host UI (F6 settings) is open.
//   - When separate_hud_overlay is active (SGSR 2 / temporal upscaler / FG), MUST return false so
//     IssueSwap composites out.native_hud_view (mode 6) over native_scene_view while keeping
//     native_scene_view as hud_snapshot_view for clean HUD-less upscaling.
//   - When native HUD was baked directly into the main scene target (!separate_hud_overlay), skip
//     Xenos hud_trans_view compositing to prevent double-HUD draw.
inline constexpr bool ComputeFm3SkipHudComposite(bool host_ui_open, bool draw_native_hud,
                                                 bool separate_hud_overlay,
                                                 uint32_t compare_mode) {
  if (host_ui_open) return true;
  if (separate_hud_overlay) return false;
  return draw_native_hud && (compare_mode == 0u);
}

// Returns the ordered FM3 Disc 2 mount candidates:
//   1. Unpacked Xbox 360 Marketplace content: <content_root>/0000000000000000/4D53084D/00000002
//   2. Raw extracted Disc 2 fallback:         <disc2_root> (default <game_root>/../disc2-raw)
inline std::vector<std::filesystem::path> BuildFm3Disc2Candidates(
    const std::filesystem::path& game_root, std::string_view content_flag,
    std::string_view disc2_flag) {
  const std::filesystem::path base = game_root.parent_path();
  const std::filesystem::path content_root =
      content_flag.empty() ? (base / "content") : std::filesystem::path(content_flag);
  const std::filesystem::path unpacked_pkg_dir =
      content_root / "0000000000000000" / "4D53084D" / "00000002";
  const std::filesystem::path disc2_raw =
      disc2_flag.empty() ? (base / "disc2-raw") : std::filesystem::path(disc2_flag);
  return {unpacked_pkg_dir, disc2_raw};
}

// FM3 GPU->CPU readback exemptions preserved during Stage 4 PM4 IB fast-skip:
//   - 32x512: road detail strips (DXT1 CPU compose)
//   - 512x256 / 256x128: car preview & saved thumbnails
//   - 512x288: cockpit CDigitalGauge resolve texture (Dash_*.bgf, submat == 16u)
//   - 2048x2048 / 1024x1024: car livery vinyl compositing & CPU DXT compression
inline constexpr const char* kDefaultReadbackResolveSizes = "32x512,512x256,256x128,512x288";
inline constexpr const char* kDefaultReadbackEnclosingSizes = "2048x2048,1024x1024";
inline constexpr uint32_t kStage4ReadbackClearDelayFrames = 60u;

// Dynamic Stage 4 GPU->CPU readback exemption gating (command_processor.cpp stage4_full_skip):
//   - Keep full readback exemptions (road strips, liveries, thumbnails, 512x288 cockpit gauges)
//     enabled during menus, showroom, pause, rewind, compare modes, cockpit camera (camera_mode==0),
//     and the first 60 frames after a track load/switch.
//   - Clear readback exemptions once in steady pure Stage 4 chase/bumper/hood driving so ShiftGlue's
//     stage4_full_skip activates (0 Xenos draws, 0 Xenos fence waits!).
// Forward verified borrowed Vulkan device feature bits (from ShiftGlue VulkanCommandProcessor
// info.enabled_feature_bits) to ShiftBorrowedVulkanDesc::enabled_features so gpu_world_
// indirect culling (SHIFT_VK_FEAT_GPU_DRIVEN | SHIFT_VK_FEAT_DRAW_INDIRECT_COUNT) activates
// strictly when the live Vulkan device actually enabled multiDrawIndirect + drawIndirectCount.
inline constexpr uint32_t kShiftVkFeatSamplerAnisotropy = 1u << 0;
inline constexpr uint32_t kShiftVkFeatBcCompression = 1u << 1;
inline constexpr uint32_t kShiftVkFeatDepthClamp = 1u << 2;
inline constexpr uint32_t kShiftVkFeatGpuDriven = 1u << 3;
inline constexpr uint32_t kShiftVkFeatDrawIndirectCount = 1u << 4;

inline constexpr uint32_t ResolveFm3BorrowedVkFeatures(uint32_t device_enabled_feature_bits) {
  if (device_enabled_feature_bits == 0u) {
    return kShiftVkFeatSamplerAnisotropy | kShiftVkFeatBcCompression | kShiftVkFeatDepthClamp;
  }
  uint32_t out = device_enabled_feature_bits;
  if ((out & kShiftVkFeatGpuDriven) == 0u) {
    out &= ~kShiftVkFeatDrawIndirectCount;
  }
  return out;
}

inline constexpr bool ShouldEnableFm3ReadbackExemptions(bool full_stage4_active,
                                                        bool is_cockpit_view,
                                                        uint32_t frames_since_track_load) {
  if (!full_stage4_active) return true;
  if (is_cockpit_view) return true;
  if (frames_since_track_load < kStage4ReadbackClearDelayFrames) return true;
  return false;
}

inline bool CsvContainsToken(std::string_view csv, std::string_view token) {
  size_t pos = 0;
  while (pos <= csv.size()) {
    const size_t comma = csv.find(',', pos);
    const size_t end = (comma == std::string_view::npos) ? csv.size() : comma;
    std::string_view part = csv.substr(pos, end - pos);
    while (!part.empty() && std::isspace(static_cast<unsigned char>(part.front()))) {
      part.remove_prefix(1);
    }
    while (!part.empty() && std::isspace(static_cast<unsigned char>(part.back()))) {
      part.remove_suffix(1);
    }
    if (part == token) return true;
    if (comma == std::string_view::npos) break;
    pos = comma + 1;
  }
  return false;
}

// Verifies all required FM3 readback exemption sizes are configured before Stage 4 fast-skip.
inline bool ValidateFm3ReadbackExemptions(std::string_view resolve_sizes,
                                          std::string_view enclosing_sizes) {
  return CsvContainsToken(resolve_sizes, "32x512") &&
         CsvContainsToken(resolve_sizes, "512x256") &&
         CsvContainsToken(resolve_sizes, "256x128") &&
         CsvContainsToken(resolve_sizes, "512x288") &&
         CsvContainsToken(enclosing_sizes, "2048x2048") &&
         CsvContainsToken(enclosing_sizes, "1024x1024");
}

// Pure 300 ms debouncer for hot-reload native graphics preset changes (eliminates multi-second
// pipeline rebuild freezes when stepping through presets in F6 Settings or F3 Debug).
struct GraphicsPresetDebouncer {
  bool has_applied = false;
  uint64_t applied_hash = 0u;
  bool has_pending = false;
  uint64_t pending_hash = 0u;
  uint64_t pending_since_ns = 0u;

  void Reset() {
    has_applied = false;
    applied_hash = 0u;
    has_pending = false;
    pending_hash = 0u;
    pending_since_ns = 0u;
  }

  void MarkApplied(uint64_t hash) {
    has_applied = true;
    applied_hash = hash;
    has_pending = false;
  }

  // Returns true iff `desired_hash` should be submitted to shift_render_set_graphics now.
  bool ShouldApply(uint64_t desired_hash, uint64_t now_ns,
                   uint64_t debounce_ns = kGraphicsDebounceNs) {
    if (!has_applied) {
      has_pending = false;
      return true;
    }
    if (desired_hash == applied_hash) {
      has_pending = false;
      return false;
    }
    if (!has_pending || pending_hash != desired_hash) {
      has_pending = true;
      pending_hash = desired_hash;
      pending_since_ns = now_ns;
      return false;
    }
    if (now_ns >= pending_since_ns && (now_ns - pending_since_ns) >= debounce_ns) {
      has_pending = false;
      return true;
    }
    return false;
  }
};

// Hardware capability classification matching Pinyon's HardwareProfile contract.
enum class Fm3HardwareTier : uint8_t {
  kIntegratedLow = 0,
  kMidDesktop = 1,
  kHighDesktop = 2,
  kMobile60 = 3,
};

struct Fm3HardwareCapabilityInput {
  std::string device_name;
  uint64_t vram_bytes = 0u;
  bool is_discrete = true;
  bool is_mobile = false;
  std::vector<std::string> available_upscalers;
  std::vector<std::string> available_frame_generators;
};

struct Fm3HardwareProfile {
  Fm3HardwareTier tier = Fm3HardwareTier::kMidDesktop;
  uint32_t recommended_quality_preset = kDefaultQualityPreset;
  std::string recommended_upscaler = "fsr";
  std::string recommended_frame_generator = "off";
  std::string tier_label = "DESKTOP";
  std::vector<std::string> supported_upscalers;
  std::vector<std::string> supported_frame_generators;
};

inline std::string ToLowerAscii(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  return out;
}

inline bool ContainsIdCI(const std::vector<std::string>& list, std::string_view id) {
  const std::string needle = ToLowerAscii(id);
  for (const auto& item : list) {
    if (ToLowerAscii(item) == needle) return true;
  }
  return false;
}

inline Fm3HardwareProfile DetectFm3HardwareProfile(const Fm3HardwareCapabilityInput& in) {
  Fm3HardwareProfile prof{};
  static constexpr const char* kKnownUpscalers[] = {"dlss", "xess", "fsr3", "fsr2",
                                                    "sgsr2", "gsr", "fsr"};
  static constexpr const char* kKnownGenerators[] = {"dlss", "fsr3", "mvfg", "lsfg"};
  for (const char* u : kKnownUpscalers) {
    if (ContainsIdCI(in.available_upscalers, u)) prof.supported_upscalers.emplace_back(u);
  }
  for (const char* g : kKnownGenerators) {
    if (ContainsIdCI(in.available_frame_generators, g)) {
      prof.supported_frame_generators.emplace_back(g);
    }
  }

  constexpr uint64_t kGiB = 1024ull * 1024ull * 1024ull;
  if (in.is_mobile) {
    prof.tier = Fm3HardwareTier::kMobile60;
    prof.tier_label = "MOBILE 60FPS";
    prof.recommended_quality_preset = 1u;  // Medium
    if (ContainsIdCI(prof.supported_upscalers, "sgsr2")) {
      prof.recommended_upscaler = "sgsr2";
    } else if (ContainsIdCI(prof.supported_upscalers, "gsr")) {
      prof.recommended_upscaler = "gsr";
    } else {
      prof.recommended_upscaler = "fsr";
    }
  } else if (!in.is_discrete || in.vram_bytes < 4ull * kGiB) {
    prof.tier = Fm3HardwareTier::kIntegratedLow;
    prof.tier_label = "INTEGRATED / LOW VRAM";
    prof.recommended_quality_preset = 1u;  // Medium
    if (ContainsIdCI(prof.supported_upscalers, "xess")) {
      prof.recommended_upscaler = "xess";
    } else if (ContainsIdCI(prof.supported_upscalers, "fsr3")) {
      prof.recommended_upscaler = "fsr3";
    } else if (ContainsIdCI(prof.supported_upscalers, "fsr2")) {
      prof.recommended_upscaler = "fsr2";
    } else if (ContainsIdCI(prof.supported_upscalers, "sgsr2")) {
      prof.recommended_upscaler = "sgsr2";
    } else {
      prof.recommended_upscaler = "fsr";
    }
  } else if (in.vram_bytes >= 8ull * kGiB) {
    prof.tier = Fm3HardwareTier::kHighDesktop;
    prof.tier_label = "HIGH-END DESKTOP";
    prof.recommended_quality_preset = 4u;  // Retail Pure
    if (ContainsIdCI(prof.supported_upscalers, "dlss")) {
      prof.recommended_upscaler = "dlss";
    } else if (ContainsIdCI(prof.supported_upscalers, "fsr3")) {
      prof.recommended_upscaler = "fsr3";
    } else if (ContainsIdCI(prof.supported_upscalers, "xess")) {
      prof.recommended_upscaler = "xess";
    } else {
      prof.recommended_upscaler = "fsr";
    }
  } else {
    prof.tier = Fm3HardwareTier::kMidDesktop;
    prof.tier_label = "MID DESKTOP";
    prof.recommended_quality_preset = 2u;  // High
    if (ContainsIdCI(prof.supported_upscalers, "dlss")) {
      prof.recommended_upscaler = "dlss";
    } else if (ContainsIdCI(prof.supported_upscalers, "fsr3")) {
      prof.recommended_upscaler = "fsr3";
    } else if (ContainsIdCI(prof.supported_upscalers, "xess")) {
      prof.recommended_upscaler = "xess";
    } else {
      prof.recommended_upscaler = "fsr";
    }
  }
  return prof;
}

// Builds the persistent warm VkPipelineCache file path (<cache_dir>/shift_forzatech_pipelines.bin).
inline std::filesystem::path BuildFm3PipelineCachePath(const std::filesystem::path& cache_dir) {
  if (cache_dir.empty()) return {};
  return cache_dir / "shift_forzatech_pipelines.bin";
}

// Normalizes a guest movie open path (e.g. "game:\\Media\\Videos\\Intro.wmv") into a clean VFS
// relative path ("Media/Videos/Intro.wmv") for shift_fmv_open_vfs(). Returns empty if not .wmv.
inline std::string NormalizeFm3FmvVfsPath(std::string_view guest_path) {
  if (guest_path.empty()) return {};
  std::string rel(guest_path);
  const size_t colon = rel.find(':');
  if (colon != std::string::npos) {
    rel = rel.substr(colon + 1);
  }
  for (char& c : rel) {
    if (c == '\\') c = '/';
  }
  while (!rel.empty() && rel.front() == '/') {
    rel.erase(rel.begin());
  }
  const std::string lower = ToLowerAscii(rel);
  if (lower.size() < 4 || lower.substr(lower.size() - 4) != ".wmv") {
    return {};
  }
  return rel;
}

// Guest deferred audio update throttling policy (src/guest_native/audio_update.cpp):
//   cmd_idx 0 = CCarAudioDeferred::Update (car engine/tires — owned by native audio; throttle to 4)
//   cmd_idx 1 = CCarAudioDeferred::UndroppableUpdate (lifecycle — NEVER throttle: 1)
//   cmd_idx 2 = CAudioManagerDeferred::Update (sole pump for CAudioEngine::Update sub_827E9500 ->
//               FMOD::EventSystem::update() & XMA ring feeding — MUST run at interval=1 so guest
//               XMA contexts never starve or log transient no-progress stalls!)
//   cmd_idx 3 = CAudioManagerDeferred::UndroppableUpdate (lifecycle — MUST run at interval=1!)
inline uint32_t ComputeFm3AudioUpdateInterval(uint32_t cmd_idx, bool native_audio_active,
                                              uint32_t user_interval, double drain_seconds) {
  if (native_audio_active) {
    if (cmd_idx == 0u) return 4u;
    return 1u;
  }
  if (cmd_idx >= 2u) return 1u;
  if (user_interval <= 1u || drain_seconds <= 0.0) return 1u;
  const double max_for_30hz = (1.0 / 30.0) / drain_seconds;
  uint32_t n = static_cast<uint32_t>(max_for_30hz);
  if (n < 1u) n = 1u;
  if (n > user_interval) n = user_interval;
  return n;
}

// Returns true iff a dynamic library candidate path should be attempted by dlopen/LoadLibrary.
// Bare sonames (e.g. "libshift_forzatech_render.so" on Android) are ALWAYS accepted even when
// filesystem::exists() would return false; absolute paths are accepted only when present on disk.
inline bool ShouldAcceptLibraryPath(const std::filesystem::path& path, bool file_exists) {
  if (path.empty()) return false;
  if (path.is_absolute() && !file_exists) return false;
  return true;
}

// Validates the promoted desktop defaults contract (native renderer, Stage 4 bypass, native FMV,
// Retail Pure preset 4, 100% scale, 300ms graphics debounce, and required readback exemptions).
inline bool ValidateFm3DesktopDefaults(const Fm3PlatformDefaults& d) {
  return std::string_view(d.native_renderer) == "native" &&
         d.bypass_stage == 4u &&
         d.quality_preset == kDefaultQualityPreset &&
         d.render_scale_pct == 100u &&
         d.native_fmv &&
         d.preset_debounce_ns == kGraphicsDebounceNs &&
         ValidateFm3ReadbackExemptions(kDefaultReadbackResolveSizes,
                                       kDefaultReadbackEnclosingSizes);
}

}  // namespace cobalt::native_renderer::forzatech_bridge::fm3_c8_promotion
