// Cobalt Shift - Forza Motorsport 3 on ShiftGlue

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <rex/ui/upscaler.h>

#include "config/host_config.h"
#include "ui/hostui/host_ui.h"
#include "ui/hostui/menu.h"

namespace cobalt::ui {

// What the settings screen reads from the running game.
struct SettingsServices {
  // The draw resolution scale the renderer uses now (0 when unknown).
  std::function<uint32_t()> draw_resolution_scale;
  // Where the latest frame reached the window, in pixels.
  std::function<std::optional<std::pair<uint32_t, uint32_t>>()> output_size;
  // The output scalers the presenter has; temporal ones say whether their
  // runtime loaded.
  std::function<std::vector<rex::ui::UpscalerInfo>()> upscalers;
  // The presenter's frame generators; no FRAME GENERATION row without one.
  std::function<std::vector<rex::ui::UpscalerInfo>()> frame_generators;
  // Closes the window the way its close button does; no row without it.
  std::function<void()> quit;
};

// The in-game settings screen (F6, or Back+Start on a pad), as in Pinyon and
// Lavender Shift: DISPLAY, GRAPHICS, AUDIO and GAMEPLAY pages over the host
// UI. Each change is applied at once and saved to `config`, with a backup
// before the first save of the session. Rows that need a restart say so.
std::unique_ptr<hostui::MenuScreen> CreateSettingsMenu(hostui::HostUi& host_ui,
                                                       config::HostConfig& config,
                                                       SettingsServices services = {});

}  // namespace cobalt::ui
