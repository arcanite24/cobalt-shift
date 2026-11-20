// Cobalt Shift - Forza Motorsport 3 on ShiftGlue

#pragma once

#include <functional>

// The main menu's PC SETTINGS row (src/menu_hooks.cpp).
namespace cobalt::menu_hooks {
// Called on a guest thread when the row is selected: post to the UI thread.
void SetSettingsHandler(std::function<void()> handler);
}  // namespace cobalt::menu_hooks
