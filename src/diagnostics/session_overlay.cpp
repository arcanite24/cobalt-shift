#include "diagnostics/session_overlay.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <imgui.h>
#include <rex/input/input.h>
#include <rex/input/input_system.h>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/overlay/debug_overlay.h>

#include "diagnostics/session_recorder.h"

namespace cobalt::diagnostics {
namespace {

constexpr std::array<const char*, 7> kTagLabels = {
    "Visual/Shader", "Missing Asset/Prop", "Cockpit/Hands", "HUD/UI4",
    "Audio",         "Hitch/Perf",         "Gameplay/Camera",
};
constexpr std::array<const char*, 7> kTagIds = {
    "visual", "missing_asset", "cockpit", "ui4", "audio", "hitch", "gameplay",
};

SessionOverlayActions g_actions{};
std::atomic<bool> g_overlay_attached{false};

class SessionHudDialog final : public rex::ui::ImGuiDialog {
 public:
  explicit SessionHudDialog(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}

  void RequestSafeClose() {
    if (popup_active_) {
      ClosePopup(/*save_default=*/true);
    }
    Close();
  }

 protected:
  void OnDraw(ImGuiIO& io) override {
    PollGamepadChords();
    const auto badge = SessionRecorder::Instance().GetBadgeSnapshot();
    if (badge.recording && !badge.headless) {
      DrawCornerBadge(io, badge);
    }
    QuickTagRequest req{};
    if (SessionRecorder::Instance().ConsumeQuickTagPopup(req) && !badge.headless) {
      OpenPopup(req);
    }
    if (popup_active_) {
      DrawQuickTagPopup(io);
    }
  }

 private:
  void OpenPopup(const QuickTagRequest& req) {
    if (!popup_active_) {
      popup_active_ = true;
      SessionRecorder::Instance().SetQuickTagPopupOpen(true);
      if (g_actions.acquire_input_capture) g_actions.acquire_input_capture();
    }
    active_req_ = req;
    selected_tags_.fill(false);
    if (req.audio_only) selected_tags_[4] = true;
    cursor_idx_ = req.audio_only ? 4 : 0;
    note_buf_[0] = '\0';
    focus_note_next_ = false;
  }

  void ClosePopup(bool use_default_if_empty) {
    std::vector<std::string> tags;
    for (size_t i = 0u; i < kTagIds.size(); ++i) {
      if (selected_tags_[i]) tags.emplace_back(kTagIds[i]);
    }
    if (tags.empty() && use_default_if_empty) {
      tags.emplace_back(active_req_.audio_only ? "audio" : "general");
    }
    SessionRecorder::Instance().UpdateBookmarkTagsAndNote(active_req_.bookmark_dir, tags,
                                                          std::string(note_buf_));
    if (popup_active_) {
      popup_active_ = false;
      SessionRecorder::Instance().SetQuickTagPopupOpen(false);
      if (g_actions.release_input_capture) g_actions.release_input_capture();
    }
  }

  void DrawCornerBadge(const ImGuiIO& io, const SessionBadgeSnapshot& badge) {
    const int total_s = static_cast<int>(badge.elapsed_sec);
    const int mm = total_s / 60;
    const int ss = total_s % 60;
    char text[128]{};
    std::snprintf(text, sizeof(text), "REC %02d:%02d | %u BMs | %u missing | %u hitches", mm, ss,
                  badge.bookmarks, badge.missing_unique, badge.hitches);
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 14.0f, 14.0f), ImGuiCond_Always,
                            ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.68f);
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##cobalt_session_badge", nullptr, kFlags)) {
      ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.30f, 1.0f), "%s", text);
    }
    ImGui::End();
  }

  void DrawQuickTagPopup(ImGuiIO& /*io*/) {
    // Handle direct 1..7 number keys, Enter to save, Esc to save default ["general"].
    for (int i = 0; i < 7; ++i) {
      if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_1 + i), false)) {
        selected_tags_[static_cast<size_t>(i)] = !selected_tags_[static_cast<size_t>(i)];
        cursor_idx_ = i;
      }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      ClosePopup(/*use_default_if_empty=*/true);
      return;
    }

    ImGui::SetNextWindowPos(ImVec2(18.0f, 18.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(390.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.90f);
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings;
    const std::string title =
        std::string(active_req_.audio_only ? "Audio Clip Tag: "
                                           : (active_req_.deep ? "Deep Bookmark: " : "Bookmark: ")) +
        active_req_.bookmark_id + "###cobalt_quick_tag";
    if (ImGui::Begin(title.c_str(), nullptr, kFlags)) {
      ImGui::TextDisabled("1-7 or D-pad+A toggles tags | Enter/A saves | Esc/B default");
      ImGui::Separator();
      for (int i = 0; i < 7; ++i) {
        const bool is_cur = (i == cursor_idx_);
        if (is_cur) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.85f, 0.35f, 1.0f));
        char label[64]{};
        std::snprintf(label, sizeof(label), "[%d] %s%s", i + 1, kTagLabels[static_cast<size_t>(i)],
                      is_cur ? " <" : "");
        ImGui::Checkbox(label, &selected_tags_[static_cast<size_t>(i)]);
        if (is_cur) ImGui::PopStyleColor();
      }
      ImGui::Separator();
      if (focus_note_next_) {
        ImGui::SetKeyboardFocusHere();
        focus_note_next_ = false;
      }
      const bool enter_in_note =
          ImGui::InputTextWithHint("##note", "Optional 1-line note...", note_buf_,
                                   sizeof(note_buf_), ImGuiInputTextFlags_EnterReturnsTrue);
      if (ImGui::Button("Save (Enter)", ImVec2(140.0f, 0.0f)) || enter_in_note) {
        ClosePopup(/*use_default_if_empty=*/true);
      }
      ImGui::SameLine();
      if (ImGui::Button("Skip (Esc)", ImVec2(120.0f, 0.0f))) {
        ClosePopup(/*use_default_if_empty=*/true);
      }
    }
    ImGui::End();
  }

  void PollGamepadChords() {
    if (!g_actions.input_system) return;
    rex::input::X_INPUT_STATE st{};
    if (g_actions.input_system->GetState(0u, &st) != 0u) return;
    const uint16_t btns = static_cast<uint16_t>(st.gamepad.buttons);
    const uint16_t rising = static_cast<uint16_t>(btns & ~prev_buttons_);
    prev_buttons_ = btns;

    if (popup_active_) {
      if (rising & rex::input::X_INPUT_GAMEPAD_DPAD_UP) cursor_idx_ = (cursor_idx_ + 6) % 7;
      if (rising & rex::input::X_INPUT_GAMEPAD_DPAD_DOWN) cursor_idx_ = (cursor_idx_ + 1) % 7;
      if (rising & rex::input::X_INPUT_GAMEPAD_Y) {
        selected_tags_[static_cast<size_t>(cursor_idx_)] =
            !selected_tags_[static_cast<size_t>(cursor_idx_)];
      }
      if (rising & rex::input::X_INPUT_GAMEPAD_A) ClosePopup(/*use_default_if_empty=*/true);
      if (rising & rex::input::X_INPUT_GAMEPAD_B) ClosePopup(/*use_default_if_empty=*/true);
      return;
    }

    const bool view_held = (btns & rex::input::X_INPUT_GAMEPAD_BACK) != 0u;
    if (!view_held) return;
    if ((rising & rex::input::X_INPUT_GAMEPAD_RIGHT_SHOULDER) && g_actions.trigger_quick_bookmark) {
      g_actions.trigger_quick_bookmark();
    } else if ((rising & rex::input::X_INPUT_GAMEPAD_LEFT_SHOULDER) &&
               g_actions.trigger_deep_bookmark) {
      g_actions.trigger_deep_bookmark();
    } else if ((rising & rex::input::X_INPUT_GAMEPAD_X) && g_actions.trigger_audio_clip) {
      g_actions.trigger_audio_clip();
    }
  }

  bool popup_active_ = false;
  bool focus_note_next_ = false;
  int cursor_idx_ = 0;
  uint16_t prev_buttons_ = 0u;
  QuickTagRequest active_req_{};
  std::array<bool, 7> selected_tags_{};
  char note_buf_[256]{};
};

SessionHudDialog* g_dialog = nullptr;

void DrawSessionDebugSection() {
  const auto badge = SessionRecorder::Instance().GetBadgeSnapshot();
  ImGui::Text("Session: %s", badge.recording ? "RECORDING" : "Idle");
  if (badge.recording) {
    ImGui::Text("Elapsed: %.1fs | BMs: %u | Missing: %u | Hitches: %u", badge.elapsed_sec,
                badge.bookmarks, badge.missing_unique, badge.hitches);
    ImGui::TextWrapped("Dir: %s", badge.session_dir.c_str());
  }
  if (ImGui::Button("Quick BM [F12]") && g_actions.trigger_quick_bookmark) {
    g_actions.trigger_quick_bookmark();
  }
  ImGui::SameLine();
  if (ImGui::Button("Deep BM [Shift+F12]") && g_actions.trigger_deep_bookmark) {
    g_actions.trigger_deep_bookmark();
  }
  ImGui::SameLine();
  if (ImGui::Button("Audio 10s [F11]") && g_actions.trigger_audio_clip) {
    g_actions.trigger_audio_clip();
  }
  if (g_actions.toggle_recording) {
    if (ImGui::Button(badge.recording ? "Stop Recording" : "Start Recording")) {
      g_actions.toggle_recording(!badge.recording);
    }
  }
}

}  // namespace

void AttachSessionOverlay(rex::ui::ImGuiDrawer* drawer, SessionOverlayActions actions) {
  g_actions = std::move(actions);
  if (!g_overlay_attached.exchange(true)) {
    rex::ui::RegisterDebugOverlaySection("session_recorder", &DrawSessionDebugSection);
  }
  if (drawer && !g_dialog) {
    g_dialog = new SessionHudDialog(drawer);
  }
}

void DetachSessionOverlay() {
  if (g_dialog) {
    g_dialog->RequestSafeClose();
    g_dialog = nullptr;
  }
  if (g_overlay_attached.exchange(false)) {
    rex::ui::UnregisterDebugOverlaySection("session_recorder");
  }
  g_actions = {};
}

}  // namespace cobalt::diagnostics
