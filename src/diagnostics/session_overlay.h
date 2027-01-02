#pragma once

#include <functional>
#include <string>

namespace rex::input {
class InputSystem;
}
namespace rex::ui {
class ImGuiDrawer;
}

namespace cobalt::diagnostics {

struct SessionOverlayActions {
  std::function<void()> trigger_quick_bookmark;
  std::function<void()> trigger_deep_bookmark;
  std::function<void()> trigger_audio_clip;
  std::function<void(bool start)> toggle_recording;
  std::function<void()> acquire_input_capture;
  std::function<void()> release_input_capture;
  rex::input::InputSystem* input_system = nullptr;
};

void AttachSessionOverlay(rex::ui::ImGuiDrawer* drawer, SessionOverlayActions actions);
void DetachSessionOverlay();

}  // namespace cobalt::diagnostics
