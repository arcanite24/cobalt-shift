// Cobalt Shift - Forza Motorsport 3 on ShiftGlue
//
// The in-game settings menu (F6), after Lavender Shift's (src/ui/settings_menu.cpp
// there): the same rows and rules where FM3 has the setting, over the same host
// UI. The temporal output scalers (FSR 2/3, DLSS) and frame generation read the
// depth, camera motion and HUD-free frame that ShiftGlue builds for FM3 with
// fh1_hud_pass fm3 (src/cobalt_shift_app.h).

#include "ui/settings_menu.h"

#include <algorithm>
#include <iterator>
#include <cctype>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>

#include "diagnostics.h"
#include "frontend_rate.h"
#include "native_renderer/forzatech_bridge/fm3_c8_promotion.h"

namespace cobalt::ui {
namespace {

using hostui::MenuRow;
using hostui::MenuScreen;

// One choice of a setting: the label shown and the TOML literal each
// setting takes (several for choices such as the resolution scale, which
// sets both axes).
struct Choice {
  std::string label;
  std::vector<std::pair<std::string, std::string>> values;
};

std::string Unquote(std::string_view literal) {
  if (literal.size() >= 2 && literal.front() == '"' && literal.back() == '"') {
    literal = literal.substr(1, literal.size() - 2);
  }
  return std::string(literal);
}

// Whole-string number, so "-0.5" and "-0.500000" compare equal.
std::optional<double> Number(std::string_view text) {
  const std::string copy(text);
  char* end = nullptr;
  const double value = std::strtod(copy.c_str(), &end);
  if (copy.empty() || end != copy.c_str() + copy.size()) {
    return std::nullopt;
  }
  return value;
}

bool SameValue(std::string_view a, std::string_view b) {
  const auto number_a = Number(a);
  const auto number_b = Number(b);
  if (number_a && number_b) {
    return *number_a == *number_b;
  }
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) ==
                  std::tolower(static_cast<unsigned char>(y));
         });
}

std::string Live(const std::string& name) { return rex::cvar::GetFlagByName(name); }

std::string Upper(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return char(std::toupper(c)); });
  return text;
}

bool IsTemporalEffect(std::string_view effect) {
  return SameValue(effect, "fsr2") || SameValue(effect, "fsr3") || SameValue(effect, "dlss") ||
         SameValue(effect, "xess") || SameValue(effect, "sgsr2");
}

std::string TemporalUpscalerLabel(std::string_view id) {
  return SameValue(id, "fsr2")    ? "FSR 2"
         : SameValue(id, "fsr3")  ? "FSR 3"
         : SameValue(id, "dlss")  ? "DLSS"
         : SameValue(id, "xess")  ? "XESS"
         : SameValue(id, "sgsr2") ? "SGSR 2"
                                  : Upper(std::string(id));
}

std::string FrameGeneratorLabel(std::string_view id) {
  return SameValue(id, "fsr3")   ? "FSR 3"
         : SameValue(id, "dlss") ? "DLSS FG"
         : SameValue(id, "mvfg") ? "MVFG"
         : SameValue(id, "lsfg") ? "LSFG"
                                 : Upper(std::string(id));
}

// The values the restart rows started this session with, read when the menu
// first opens (before any of its changes), for their RESTART badge.
std::map<std::string, std::string>& StartValues() {
  static std::map<std::string, std::string> values;
  return values;
}

// Screens of one opening of the menu. The root screen's rows own the pages,
// so each function here may capture `this` through shared_from_this.
class SettingsPages : public std::enable_shared_from_this<SettingsPages> {
 public:
  SettingsPages(hostui::HostUi& host_ui, config::HostConfig& config, SettingsServices services)
      : host_ui_(host_ui), config_(config), services_(std::move(services)) {}

  std::unique_ptr<MenuScreen> Root();

 private:
  // The value in the settings file, or the running one.
  std::string Saved(const std::string& name) const {
    return config_.Get(name).value_or(Live(name));
  }
  int Find(const std::vector<Choice>& choices, bool saved) const {
    for (size_t i = 0; i < choices.size(); ++i) {
      bool all = true;
      for (const auto& [name, literal] : choices[i].values) {
        all = all && SameValue(saved ? Unquote(Saved(name)) : Live(name), Unquote(literal));
      }
      if (all) {
        return int(i);
      }
    }
    return -1;
  }

  // restart: the values are only saved, for the next start; the row shows
  // the saved choice and RESTART while it differs from the running one.
  MenuRow Setting(std::string label, std::vector<Choice> choices, bool restart = false);
  MenuRow Toggle(std::string label, std::string name, bool restart = false);
  MenuRow Page(std::string label, std::unique_ptr<MenuScreen> (SettingsPages::*page)());
  std::string ResolutionLine() const;
  bool TemporalUpscalerAvailable(std::string_view id) const {
    if (!services_.upscalers) return false;
    for (const rex::ui::UpscalerInfo& info : services_.upscalers()) {
      if (SameValue(info.id, id)) return info.available;
    }
    return false;
  }
  void Save();

  std::unique_ptr<MenuScreen> Display();
  std::unique_ptr<MenuScreen> Upscaling();
  std::unique_ptr<MenuScreen> Graphics();
  std::unique_ptr<MenuScreen> Audio();
  std::unique_ptr<MenuScreen> Gameplay();

  hostui::HostUi& host_ui_;
  config::HostConfig& config_;
  SettingsServices services_;
};

// The row shows the choice that matches the running values (CUSTOM when
// none does) and applies the next one at once: every value is set live and
// saved. A setting that does not apply live is logged, since a live row must
// not offer one (it would silently do nothing).
MenuRow SettingsPages::Setting(std::string label, std::vector<Choice> choices, bool restart) {
  auto names = std::make_shared<std::vector<std::string>>();
  for (const auto& choice : choices) {
    for (const auto& [name, literal] : choice.values) {
      const auto* flag = rex::cvar::GetFlagInfo(name);
      if (!flag) {
        REXLOG_WARN("Settings: {} offers unknown setting {}", label, name);
      } else if (!restart && flag->lifecycle != rex::cvar::Lifecycle::kHotReload) {
        REXLOG_WARN("Settings: {} sets {}, which does not apply live", label, name);
      }
      if (std::find(names->begin(), names->end(), name) == names->end()) {
        names->push_back(name);
      }
    }
  }
  MenuRow row;
  row.label = std::move(label);
  if (restart) {
    for (const auto& name : *names) StartValues().try_emplace(name, Live(name));
    row.restart_pending = [this, names] {
      for (const auto& name : *names) {
        if (!SameValue(Unquote(Saved(name)), StartValues()[name])) return true;
      }
      return false;
    };
  }
  auto shared = std::make_shared<std::vector<Choice>>(std::move(choices));
  row.value = [this, shared, restart] {
    const int index = Find(*shared, restart);
    return index >= 0 ? (*shared)[size_t(index)].label : std::string("CUSTOM");
  };
  row.adjust = [this, shared, restart, label = row.label](int direction) {
    const auto& choices = *shared;
    const int count = int(choices.size());
    const int current = Find(choices, restart);
    const int next = current < 0 ? 0 : (current + direction + count) % count;
    std::string values;
    for (const auto& [name, literal] : choices[size_t(next)].values) {
      config_.Set(name, literal);
      if (!restart) {
        rex::cvar::SetFlagByName(name, Unquote(literal));
      }
      values += (values.empty() ? "" : " ") + name + "=" + Unquote(literal);
    }
    diagnostics::RecordEvent("settings.changed", {{"row", label},
                                                  {"choice", choices[size_t(next)].label},
                                                  {"values", values}});
    Save();
  };
  return row;
}

MenuRow SettingsPages::Toggle(std::string label, std::string name, bool restart) {
  return Setting(std::move(label), {{"OFF", {{name, "false"}}}, {"ON", {{name, "true"}}}},
                 restart);
}

MenuRow SettingsPages::Page(std::string label,
                            std::unique_ptr<MenuScreen> (SettingsPages::*page)()) {
  MenuRow row;
  row.label = std::move(label);
  row.activate = [self = shared_from_this(), page] { self->host_ui_.Push(((*self).*page)()); };
  return row;
}

void SettingsPages::Save() {
  if (!config_.Save()) {
    REXLOG_ERROR("Settings: could not write {}", rex::path_to_utf8(config_.path()));
  }
}

// FM3 renders its 1280x720 output times the resolution scale.
std::string SettingsPages::ResolutionLine() const {
  uint32_t scale = services_.draw_resolution_scale ? services_.draw_resolution_scale() : 0;
  if (!scale) {
    const auto value = Number(Live("draw_resolution_scale_x"));
    scale = value && *value >= 1 ? uint32_t(*value) : 1;
  }
  const uint32_t render_width = 1280 * scale, render_height = 720 * scale;
  const auto size = [](uint32_t width, uint32_t height) {
    return std::to_string(width) + "X" + std::to_string(height);
  };
  std::string line = "RENDERS " + size(render_width, render_height);
  const auto output = services_.output_size ? services_.output_size() : std::nullopt;
  if (!output || !output->first || !output->second) {
    return line;
  }
  const auto [output_width, output_height] = *output;
  const std::string effect = Unquote(Live("present_effect"));
  if (output_width == render_width && output_height == render_height) {
    if (IsTemporalEffect(effect) && TemporalUpscalerAvailable(effect)) {
      return line + ", " + TemporalUpscalerLabel(effect) + " ANTI-ALIASES AT THAT SIZE";
    }
    return line + ", SHOWN AT THAT SIZE";
  }
  if (output_width * output_height < render_width * render_height) {
    return line + ", DOWNSCALED TO " + size(output_width, output_height);
  }
  std::string upscaler = SameValue(effect, "fsr")   ? ", FSR 1 UPSCALES TO "
                         : SameValue(effect, "gsr") ? ", GSR UPSCALES TO "
                         : IsTemporalEffect(effect)
                             ? ", " + TemporalUpscalerLabel(effect) + " UPSCALES TO "
                             : std::string(", STRETCHED TO ");
  std::string unavailable;
  if (IsTemporalEffect(effect) && !TemporalUpscalerAvailable(effect)) {
    upscaler = ", FSR 1 UPSCALES TO ";
    unavailable = " (" + TemporalUpscalerLabel(effect) + " UNAVAILABLE)";
  }
  return line + upscaler + size(output_width, output_height) + unavailable;
}

std::unique_ptr<MenuScreen> SettingsPages::Display() {
  std::vector<MenuRow> rows;
  rows.push_back(Toggle("FULLSCREEN", "fullscreen"));
  // Both apply live (the SDK's ApplyConfiguredSizeAndMonitor).
  rows.push_back(Setting("MONITOR",
                         {{"DEFAULT", {{"monitor", "0"}}},
                          {"1", {{"monitor", "1"}}},
                          {"2", {{"monitor", "2"}}},
                          {"3", {{"monitor", "3"}}}}));
  {
    std::vector<Choice> sizes = {{"DEFAULT", {{"window_width", "0"}, {"window_height", "0"}}}};
    for (const auto& [width, height] : {std::pair{1280, 720}, std::pair{1600, 900},
                                        std::pair{1920, 1080}, std::pair{2560, 1440},
                                        std::pair{3840, 2160}}) {
      sizes.push_back({std::to_string(width) + "X" + std::to_string(height),
                       {{"window_width", std::to_string(width)},
                        {"window_height", std::to_string(height)}}});
    }
    rows.push_back(Setting("WINDOW SIZE", std::move(sizes)));
  }
  rows.push_back(Setting("ASPECT RATIO",
                         {{"LETTERBOX", {{"present_letterbox", "true"},
                                         {"present_allow_overscan_cutoff", "false"}}},
                          {"CROP", {{"present_letterbox", "true"},
                                    {"present_allow_overscan_cutoff", "true"}}},
                          {"STRETCH", {{"present_letterbox", "false"},
                                       {"present_allow_overscan_cutoff", "false"}}}}));
  rows.push_back(Toggle("VSYNC", "vsync"));
  // FM3 runs its main loop once per guest vblank, and the SDK fires those at
  // twice the render limit (FH1 waits for two), so the limit is half the
  // frame rate: Cobalt's default of 30 is 60 fps (src/cobalt_shift_app.h).
  // The running limit is the front end's own while in the menus (at most
  // 120 fps, src/frontend_rate.cpp), so the row shows and sets the player's.
  {
    static constexpr std::pair<const char*, int> kRates[] = {
        {"30", 15}, {"60", 30}, {"120", 60}, {"144", 72}, {"UNLOCKED", 1000}};
    MenuRow rate;
    rate.label = "FRAME RATE";
    const auto current = [] {
      const int limit = frontend_rate::PlayerLimit();
      for (size_t i = 0; i < std::size(kRates); ++i) {
        if (kRates[i].second == limit) return int(i);
      }
      return -1;
    };
    rate.value = [current] {
      const int index = current();
      return index >= 0 ? std::string(kRates[index].first) : std::string("CUSTOM");
    };
    rate.adjust = [this, current](int direction) {
      const int count = int(std::size(kRates));
      const int index = current();
      const int next = index < 0 ? 1 : (index + direction + count) % count;
      const std::string limit = std::to_string(kRates[next].second);
      config_.Set("pinyon_shift_fh1_render_fps_limit", limit);
      frontend_rate::SetPlayerLimit(kRates[next].second);
      diagnostics::RecordEvent("settings.changed", {{"row", "FRAME RATE"},
                                                    {"choice", kRates[next].first},
                                                    {"values", "limit=" + limit}});
      Save();
    };
    rows.push_back(std::move(rate));
  }
  // Pinyon's UP-8.2: a generated frame after each real one. Windows only,
  // where FSR 3, DLSS and LSFG have run.
#if defined(_WIN32)
  if (services_.frame_generators) {
    std::vector<Choice> generators = {{"OFF", {{"present_frame_generation", "\"off\""}}}};
    const std::string saved = Unquote(Live("present_frame_generation"));
    for (const rex::ui::UpscalerInfo& info : services_.frame_generators()) {
      if (info.available || SameValue(saved, info.id)) {
        generators.push_back({FrameGeneratorLabel(info.id),
                              {{"present_frame_generation", "\"" + info.id + "\""}}});
      }
    }
    if (generators.size() > 1) {
      rows.push_back(Setting("FRAME GENERATION", std::move(generators)));
    }
  }
#endif
  {
    std::vector<Choice> scaling = {{"BILINEAR", {{"present_effect", "\"bilinear\""}}},
                                   {"CAS", {{"present_effect", "\"cas\""}}},
                                   {"FSR 1", {{"present_effect", "\"fsr\""}}}};
    std::vector<rex::ui::UpscalerInfo> upscalers =
        services_.upscalers ? services_.upscalers() : std::vector<rex::ui::UpscalerInfo>{};
    std::stable_sort(upscalers.begin(), upscalers.end(),
                     [](const auto& a, const auto& b) { return a.id < b.id; });
    // Snapdragon GSR 1, spatial like FSR 1, where the presenter has it.
    for (const rex::ui::UpscalerInfo& info : upscalers) {
      if (info.id == "gsr" && info.available) {
        scaling.push_back({"GSR", {{"present_effect", "\"gsr\""}}});
      }
    }
    for (const rex::ui::UpscalerInfo& info : upscalers) {
      if (info.kind == rex::ui::UpscalerKind::kTemporal && info.available) {
        scaling.push_back(
            {TemporalUpscalerLabel(info.id), {{"present_effect", "\"" + info.id + "\""}}});
      }
    }
    rows.push_back(Setting("OUTPUT SCALING", std::move(scaling)));
  }
  // RCAS's sharpness under FSR 1 and the temporal upscalers, or CAS's own
  // under CAS: each effect keeps its level. CAS always sharpens: 0, its
  // default, is its usual amount. GSR has no RCAS pass.
  {
    MenuRow rcas = Setting("SHARPENING", {{"OFF", {{"present_fsr_sharpness_reduction", "2.0"}}},
                                          {"LOW", {{"present_fsr_sharpness_reduction", "1.0"}}},
                                          {"MEDIUM", {{"present_fsr_sharpness_reduction", "0.5"}}},
                                          {"HIGH", {{"present_fsr_sharpness_reduction", "0.2"}}},
                                          {"MAX", {{"present_fsr_sharpness_reduction", "0.0"}}}});
    MenuRow cas = Setting("SHARPENING", {{"LOW", {{"present_cas_additional_sharpness", "0.0"}}},
                                         {"MEDIUM", {{"present_cas_additional_sharpness", "0.33"}}},
                                         {"HIGH", {{"present_cas_additional_sharpness", "0.67"}}},
                                         {"MAX", {{"present_cas_additional_sharpness", "1.0"}}}});
    const auto effect = [] { return Unquote(Live("present_effect")); };
    MenuRow sharpening;
    sharpening.label = "SHARPENING";
    sharpening.enabled = [effect] {
      return !SameValue(effect(), "bilinear") && !SameValue(effect(), "gsr");
    };
    sharpening.value = [effect, rcas = rcas.value, cas = cas.value] {
      return SameValue(effect(), "cas") ? cas() : rcas();
    };
    sharpening.adjust = [effect, rcas = rcas.adjust, cas = cas.adjust](int direction) {
      if (SameValue(effect(), "cas")) {
        cas(direction);
      } else {
        rcas(direction);
      }
    };
    rows.push_back(std::move(sharpening));
  }
  rows.push_back(Toggle("DITHERING", "present_dither"));
  rows.push_back(Page("UPSCALING AND FRAME GENERATION", &SettingsPages::Upscaling));
  auto note = [self = shared_from_this()] {
    const std::string generator = Unquote(Live("present_frame_generation"));
    if (!generator.empty() && !SameValue(generator, "off")) {
      // Below about 50 real frames a second the generated ones show their
      // errors and the input lag grows (AMD's and NVIDIA's guidance).
      const double shown_per_real =
          SameValue(generator, "lsfg")
              ? std::clamp(std::atof(Live("present_frame_generation_multiplier").c_str()), 2.0,
                           4.0)
              : 2.0;
      // FRAME RATE's limit is half the real frame rate (see above).
      const int limit = frontend_rate::PlayerLimit();
      if (limit > 0 && limit < 1000) {
        return fmt::format("FRAME GENERATION: {} REAL FRAMES A SECOND, {} SHOWN", 2 * limit,
                           int(2 * limit * shown_per_real));
      }
    }
    return self->ResolutionLine();
  };
  return std::make_unique<MenuScreen>("DISPLAY", std::move(rows), std::move(note));
}

// What each provider lets the player choose beyond OUTPUT SCALING, SHARPENING
// and FRAME GENERATION on DISPLAY (Lavender's issue #1094). The upscale mode
// (DLAA, quality, ...) follows from the render size and the output size
// (RESOLUTION SCALE on GRAPHICS and the window), as the providers pick it, so
// the page shows it rather than setting it.
std::unique_ptr<MenuScreen> SettingsPages::Upscaling() {
  std::vector<MenuRow> rows;
  const auto offered = [](const std::vector<rex::ui::UpscalerInfo>& infos, std::string_view id) {
    return std::any_of(infos.begin(), infos.end(),
                       [&](const auto& info) { return SameValue(info.id, id) && info.available; });
  };
  const std::vector<rex::ui::UpscalerInfo> generators =
      services_.frame_generators ? services_.frame_generators()
                                 : std::vector<rex::ui::UpscalerInfo>{};
  if (TemporalUpscalerAvailable("dlss")) {
    // J and K are DLSS 4's transformer model, L and M DLSS 4.5's; DEFAULT is
    // the runtime's choice, which the NVIDIA app's override replaces.
    rows.push_back(Setting("DLSS MODEL", {{"DEFAULT", {{"present_dlss_preset", "\"default\""}}},
                                          {"J (TRANSFORMER)", {{"present_dlss_preset", "\"j\""}}},
                                          {"K (TRANSFORMER)", {{"present_dlss_preset", "\"k\""}}},
                                          {"L (TRANSFORMER 2)", {{"present_dlss_preset", "\"l\""}}},
                                          {"M (TRANSFORMER 2)", {{"present_dlss_preset", "\"m\""}}}}));
  }
  // ShiftGlue's texture_mip_lod_bias_upscaler: under FSR 2/3 or DLSS each
  // texture picks the mip the output size would, log2(render / output) on
  // top of TEXTURE DETAIL.
  if (TemporalUpscalerAvailable("dlss") || TemporalUpscalerAvailable("fsr2") ||
      TemporalUpscalerAvailable("fsr3")) {
    rows.push_back(Setting("UPSCALED TEXTURE DETAIL",
                           {{"OUTPUT SIZE", {{"texture_mip_lod_bias_upscaler", "true"}}},
                            {"RENDER SIZE", {{"texture_mip_lod_bias_upscaler", "false"}}}}));
  }
  rows.push_back(Toggle("HUD KEPT OUT OF GENERATED FRAMES", "present_frame_generation_hud"));
  if (offered(generators, "lsfg")) {
    // Frames shown per real one; FSR 3 and DLSS stay at 2X.
    rows.push_back(Setting("LSFG FRAMES", {{"2X", {{"present_frame_generation_multiplier", "2"}}},
                                           {"3X", {{"present_frame_generation_multiplier", "3"}}},
                                           {"4X", {{"present_frame_generation_multiplier", "4"}}}}));
    rows.push_back(Setting("LSFG MODE", {{"QUALITY", {{"present_lsfg_performance", "false"}}},
                                         {"PERFORMANCE", {{"present_lsfg_performance", "true"}}}},
                           true));
    rows.push_back(Setting("LSFG FLOW SCALE", {{"100%", {{"present_lsfg_flow_scale", "1.0"}}},
                                               {"75%", {{"present_lsfg_flow_scale", "0.75"}}},
                                               {"50%", {{"present_lsfg_flow_scale", "0.5"}}},
                                               {"25%", {{"present_lsfg_flow_scale", "0.25"}}}},
                           true));
  }
  auto note = [this] {
    const std::string effect = Unquote(Live("present_effect"));
    const auto output = services_.output_size ? services_.output_size() : std::nullopt;
    uint32_t scale = services_.draw_resolution_scale ? services_.draw_resolution_scale() : 0;
    if (!scale) {
      const auto value = Number(Live("draw_resolution_scale_x"));
      scale = value && *value >= 1 ? uint32_t(*value) : 1;
    }
    const uint32_t render_width = 1280 * scale;
    if (!IsTemporalEffect(effect) || !TemporalUpscalerAvailable(effect) || !output ||
        !output->first) {
      return std::string("SET OUTPUT SCALING TO DLSS OR FSR FOR AN UPSCALE MODE");
    }
    // The thresholds the DLSS feature uses (the SDK's vulkan_dlss_upscaler.cpp);
    // FSR takes the ratio itself.
    const float ratio = float(output->first) / float(render_width);
    const char* mode = ratio <= 1.01f  ? (SameValue(effect, "dlss") ? "DLAA" : "NATIVE AA")
                       : ratio <= 1.55f ? "QUALITY"
                       : ratio <= 1.8f  ? "BALANCED"
                       : ratio <= 2.5f  ? "PERFORMANCE"
                                        : "ULTRA PERFORMANCE";
    return fmt::format("{} MODE: {} ({:.2f}X), SET BY RESOLUTION SCALE",
                       TemporalUpscalerLabel(effect), mode, ratio);
  };
  auto screen = std::make_unique<MenuScreen>("UPSCALING AND FRAME GENERATION", std::move(rows),
                                             std::move(note));
  screen->set_body("LSFG settings apply after a restart. LSFG runs from your own Lossless "
                   "Scaling (Steam) or the Lossless.dll set as present_lsfg_dll.");
  return screen;
}


std::unique_ptr<MenuScreen> SettingsPages::Graphics() {
  std::vector<MenuRow> rows;
  rows.push_back(Setting("RENDERER",
                         {{"XENOS (ORIGINAL)", {{"cobalt_native_renderer", "\"xenos\""}}},
                          {"SHIFT NATIVE", {{"cobalt_native_renderer", "\"native\""}}}}));
  rows.push_back(Setting("NATIVE QUALITY",
                         {{"RETAIL PURE", {{"cobalt_native_renderer_quality", "4"}}},
                          {"LOW", {{"cobalt_native_renderer_quality", "0"}}},
                          {"MEDIUM", {{"cobalt_native_renderer_quality", "1"}}},
                          {"HIGH", {{"cobalt_native_renderer_quality", "2"}}},
                          {"ULTRA", {{"cobalt_native_renderer_quality", "3"}}},
                          {"CUSTOM", {{"cobalt_native_renderer_quality", "5"}}}}));
  rows.push_back(Setting("NATIVE MSAA",
                         {{"OFF", {{"cobalt_native_renderer_msaa", "1"}}},
                          {"2X", {{"cobalt_native_renderer_msaa", "2"}}},
                          {"4X", {{"cobalt_native_renderer_msaa", "4"}}}}));
  rows.push_back(Setting("NATIVE SHADOWS",
                         {{"OFF", {{"cobalt_native_renderer_shadow_size", "0"}}},
                          {"1024", {{"cobalt_native_renderer_shadow_size", "1024"}}},
                          {"2048", {{"cobalt_native_renderer_shadow_size", "2048"}}},
                          {"4096", {{"cobalt_native_renderer_shadow_size", "4096"}}}}));
  rows.push_back(Setting("NATIVE RAY TRACING",
                         {{"OFF", {{"cobalt_native_renderer_rt", "0"}}},
                          {"HYBRID", {{"cobalt_native_renderer_rt", "1"}}},
                          {"PATH TRACE", {{"cobalt_native_renderer_rt", "2"}}}}));
  rows.push_back(Setting("NATIVE BYPASS STAGE",
                         {{"STAGE 1 (GPU)", {{"cobalt_native_renderer_bypass_stage", "1"}}},
                          {"STAGE 2 (CMD BUF)", {{"cobalt_native_renderer_bypass_stage", "2"}}},
                          {"STAGE 3 (DIRECT)", {{"cobalt_native_renderer_bypass_stage", "3"}}},
                          {"STAGE 4 (FULL + HUD)", {{"cobalt_native_renderer_bypass_stage", "4"}}}}));
  rows.push_back(Toggle("NATIVE WMV9 FMV", "cobalt_native_fmv"));
  rows.push_back(Setting("NATIVE COMPARE",
                         {{"OFF", {{"cobalt_native_renderer_compare", "0"}}},
                          {"SPLIT", {{"cobalt_native_renderer_compare", "1"}}},
                          {"DIFF", {{"cobalt_native_renderer_compare", "2"}}},
                          {"LOCKSTEP 3D", {{"cobalt_native_renderer_compare", "3"}}},
                          {"HUD DIFF", {{"cobalt_native_renderer_compare", "4"}}},
                          {"LOCKSTEP HUD", {{"cobalt_native_renderer_compare", "5"}}}}));
  {
    std::vector<Choice> scales;
    for (int scale = 1; scale <= 4; ++scale) {
      const std::string value = std::to_string(scale);
      scales.push_back({value + "X", {{"draw_resolution_scale_x", value},
                                      {"draw_resolution_scale_y", value}}});
    }
    rows.push_back(Setting("RESOLUTION SCALE", std::move(scales)));
  }
  // The game's own MSAA: 2x on the race scene, 4x on the car reflections.
  // Off, ShiftGlue keeps one sample of each pixel and every edge stair-steps
  // at any resolution scale.
  rows.push_back(Setting("MSAA", {{"ON", {{"fh1_msaa_single_sample", "false"},
                                          {"fh1_msaa_2x", "false"}}},
                                  {"OFF", {{"fh1_msaa_single_sample", "true"},
                                           {"fh1_msaa_2x", "false"}}}}));
  // anisotropic_override holds the Xenos filter: 3, 4 and 5 are 4x, 8x and
  // 16x; -1 keeps what each texture asks for.
  rows.push_back(Setting("ANISOTROPIC FILTERING",
                         {{"GAME", {{"anisotropic_override", "-1"}}},
                          {"4X", {{"anisotropic_override", "3"}}},
                          {"8X", {{"anisotropic_override", "4"}}},
                          {"16X", {{"anisotropic_override", "5"}}}}));
  rows.push_back(Toggle("TRILINEAR FILTERING", "force_trilinear_filtering"));
  rows.push_back(Setting("TEXTURE DETAIL",
                         {{"SOFT", {{"texture_mip_lod_bias", "0.5"}}},
                          {"DEFAULT", {{"texture_mip_lod_bias", "0.0"}}},
                          {"SHARP", {{"texture_mip_lod_bias", "-0.5"}}},
                          {"SHARPEST", {{"texture_mip_lod_bias", "-1.0"}}}}));
  // Larger mipmapped textures start at the first level that fits.
  rows.push_back(Setting("TEXTURE SIZE", {{"FULL", {{"vulkan_texture_max_size", "0"}}},
                                         {"1024", {{"vulkan_texture_max_size", "1024"}}},
                                         {"512", {{"vulkan_texture_max_size", "512"}}},
                                         {"256", {{"vulkan_texture_max_size", "256"}}}}));
  rows.push_back(Setting("POST-PROCESS AA", {{"OFF", {{"swap_post_effect", "\"none\""}}},
                                             {"FXAA", {{"swap_post_effect", "\"fxaa\""}}},
                                             {"FXAA EXTREME",
                                              {{"swap_post_effect", "\"fxaa_extreme\""}}}}));
  // FXAA covers the whole frame, HUD included: the scene-only pass and
  // ambient occlusion read a pre-HUD copy of the scene that ShiftGlue takes
  // for FH1 and FH2 only, so on FM3 they turned FXAA off every frame
  // (Cobalt sets swap_post_effect_scene_only off, src/cobalt_shift_app.h).
  // FM3-ReGPU's cuts (src/render_rates.cpp): every Nth frame.
  rows.push_back(Setting("CAR SHADOWS", {{"EVERY FRAME", {{"cobalt_shadow_rate", "1"}}},
                                         {"HALF RATE", {{"cobalt_shadow_rate", "2"}}}}));
  rows.push_back(Setting("CAR REFLECTIONS", {{"EVERY FRAME", {{"cobalt_reflect_rate", "1"}}},
                                             {"HALF RATE", {{"cobalt_reflect_rate", "2"}}},
                                             {"QUARTER RATE", {{"cobalt_reflect_rate", "4"}}}}));
  rows.push_back(Setting("MIRROR", {{"EVERY FRAME", {{"cobalt_mirror_rate", "1"}}},
                                    {"HALF RATE", {{"cobalt_mirror_rate", "2"}}}}));
  rows.push_back(Setting("CAR DETAIL",
                         {{"MAXIMUM", {{"cobalt_max_car_detail", "true"}, {"cobalt_far_car_lod", "0"}}},
                          {"GAME", {{"cobalt_max_car_detail", "false"}, {"cobalt_far_car_lod", "0"}}},
                          {"LOW", {{"cobalt_max_car_detail", "false"}, {"cobalt_far_car_lod", "3"}}},
                          {"LOWEST", {{"cobalt_max_car_detail", "false"}, {"cobalt_far_car_lod", "4"}}}}));
  // The image's tiling records are edited once, as it loads (src/scene_size.cpp).
  rows.push_back(Setting("RACE SCENE SIZE", {{"720P", {{"cobalt_scene_size", "\"\""}}},
                                             {"960X540", {{"cobalt_scene_size", "\"960x540\""}}},
                                             {"800X450", {{"cobalt_scene_size", "\"800x450\""}}}},
                         true));
  // cobalt_low_end: the integrated-GPU preset (src/cobalt_shift_app.h). Its
  // settings apply where the file leaves them at their defaults.
  rows.push_back(Toggle("LOW-END PRESET", "cobalt_low_end", true));
  auto note = [self = shared_from_this()] {
    cobalt::native_renderer::forzatech_bridge::fm3_c8_promotion::Fm3HardwareCapabilityInput hw{};
#if defined(__ANDROID__)
    hw.is_mobile = true;
#endif
    if (self->services_.upscalers) {
      for (const auto& u : self->services_.upscalers()) {
        if (u.available) hw.available_upscalers.push_back(u.id);
      }
    }
    if (self->services_.frame_generators) {
      for (const auto& g : self->services_.frame_generators()) {
        if (g.available) hw.available_frame_generators.push_back(g.id);
      }
    }
    const auto prof =
        cobalt::native_renderer::forzatech_bridge::fm3_c8_promotion::DetectFm3HardwareProfile(hw);
    return self->ResolutionLine() + " | HW: " + prof.tier_label + " (" +
           Upper(prof.recommended_upscaler) + ")";
  };
  return std::make_unique<MenuScreen>("GRAPHICS", std::move(rows), std::move(note));
}

std::unique_ptr<MenuScreen> SettingsPages::Audio() {
  std::vector<MenuRow> rows;
  rows.push_back(Toggle("MUTE", "audio_mute"));
  rows.push_back(Toggle("SHIFT NATIVE AUDIO", "cobalt_native_audio"));
  rows.push_back(Toggle("MUSIC PLAYBACK", "cobalt_music"));
  auto mix_choices = [](const char* cvar) {
    return std::vector<Choice>{{"0%", {{cvar, "0"}}},     {"25%", {{cvar, "25"}}},
                               {"50%", {{cvar, "50"}}},   {"75%", {{cvar, "75"}}},
                               {"100%", {{cvar, "100"}}}, {"125%", {{cvar, "125"}}},
                               {"150%", {{cvar, "150"}}}};
  };
  rows.push_back(Setting("ENGINE VOLUME", mix_choices("cobalt_mix_engine")));
  rows.push_back(Setting("OPPONENTS VOLUME", mix_choices("cobalt_mix_opponents")));
  rows.push_back(Setting("TYRES VOLUME", mix_choices("cobalt_mix_tyres")));
  rows.push_back(Setting("WIND VOLUME", mix_choices("cobalt_mix_wind")));
  rows.push_back(Setting("AMBIENCE VOLUME", mix_choices("cobalt_mix_ambience")));
  rows.push_back(Setting("MUSIC VOLUME", mix_choices("cobalt_mix_music")));
  return std::make_unique<MenuScreen>("AUDIO", std::move(rows));
}

std::unique_ptr<MenuScreen> SettingsPages::Gameplay() {
  std::vector<MenuRow> rows;
  // Read as the game boots (src/intro_skip.cpp).
  rows.push_back(Toggle("SKIP INTRO AND COPYRIGHT SCREENS", "cobalt_skip_intro"));
  rows.push_back(Toggle("FAST LOADING SCREENS", "cobalt_fast_loading"));
  return std::make_unique<MenuScreen>("GAMEPLAY", std::move(rows), [] {
    return std::string("INTRO SKIP APPLIES FROM THE NEXT START");
  });
}

std::unique_ptr<MenuScreen> SettingsPages::Root() {
  std::vector<MenuRow> rows;
  MenuRow resume;
  resume.label = "RESUME";
  resume.activate = [self = shared_from_this()] { self->host_ui_.Close(); };
  rows.push_back(std::move(resume));
  rows.push_back(Page("DISPLAY", &SettingsPages::Display));
  rows.push_back(Page("GRAPHICS", &SettingsPages::Graphics));
  rows.push_back(Page("AUDIO", &SettingsPages::Audio));
  rows.push_back(Page("GAMEPLAY", &SettingsPages::Gameplay));
  if (services_.quit) {
    MenuRow quit;
    quit.label = "QUIT GAME";
    quit.activate = [self = shared_from_this()] {
      self->host_ui_.Close();
      self->services_.quit();
    };
    rows.push_back(std::move(quit));
  }
  return std::make_unique<MenuScreen>("PC SETTINGS", std::move(rows));
}

}  // namespace

std::unique_ptr<hostui::MenuScreen> CreateSettingsMenu(hostui::HostUi& host_ui,
                                                       config::HostConfig& config,
                                                       SettingsServices services) {
  if (!config.Load()) {
    REXLOG_ERROR("Settings: cannot read {}; changes will not be saved",
                 rex::path_to_utf8(config.path()));
  }
  return std::make_shared<SettingsPages>(host_ui, config, std::move(services))->Root();
}

}  // namespace cobalt::ui
