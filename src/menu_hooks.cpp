// Cobalt Shift - Forza Motorsport 3 on ShiftGlue
//
// The main menu's MULTIPLAYER row (under GO RACE) becomes PC SETTINGS and
// opens the in-game settings menu (F6), as Lavender Shift turned FH2's
// pause tile and Pinyon FH1's MULTIPLAYER row. Offline the row only showed
// an Xbox LIVE popup, so nothing is lost.
//
// Selecting: CMainMenu's select handler, sub_82394FE0, branches on the row's
// action through a jump table; MULTIPLAYER (action 11, from the builder
// sub_82394068) lands at 0x823951E4, which calls its online check
// sub_823933D0 (this r26) and keeps the result in r28. The hook opens the
// settings menu instead and leaves with r28 0, the handler's "nothing to
// open" exit (0x82395B5C), so no popup and no screen change.
//
// The label: the builder makes the row's text object from IDS_Multiplayer
// (global 0x82C38FA0, table "MainMenu") with sub_828AFC40, r5 the string ID,
// at 0x82394414; the object keeps the ID and resolves it later. The hook
// gives it an ID no table has, and the lookup sub_828B9CE0(table, id) returns
// "PC SETTINGS" for it (at 0x828B9CF8, r4 the ID; the true exit 0x828B9D4C
// is its epilogue with r3 the big-endian UTF-16 text). Other screens' own
// MULTIPLAYER strings keep their IDs.

#include <cstdint>
#include <functional>
#include <mutex>
#include <string_view>
#include <utility>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "menu_hooks.h"

REXCVAR_DEFINE_BOOL(cobalt_menu_settings, true, "Cobalt",
                    "The main menu's MULTIPLAYER row becomes PC SETTINGS and opens the "
                    "settings menu (F6)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

namespace {

constexpr uint32_t kSettingsId = 0xC0BA0001u;  // in no string table
constexpr std::u16string_view kLabel = u"PC SETTINGS";

std::mutex g_mutex;
std::function<void()> g_handler;
uint32_t g_label = 0;

// The label in guest memory, made on first use.
uint32_t Label() {
  std::lock_guard lock(g_mutex);
  if (g_label) return g_label;
  auto* kernel_state = rex::system::kernel_state();
  if (!kernel_state) return 0;
  auto* memory = kernel_state->memory();
  const uint32_t size = uint32_t((kLabel.size() + 1) * 2);
  const uint32_t label = memory->SystemHeapAlloc(size);
  if (!label) return 0;
  auto* text = memory->TranslateVirtual<uint8_t*>(label);
  for (size_t i = 0; i <= kLabel.size(); ++i) {
    const char16_t c = i < kLabel.size() ? kLabel[i] : u'\0';
    text[i * 2] = uint8_t(c >> 8);
    text[i * 2 + 1] = uint8_t(c);
  }
  g_label = label;
  return label;
}

}  // namespace

namespace cobalt::menu_hooks {
void SetSettingsHandler(std::function<void()> handler) {
  std::lock_guard lock(g_mutex);
  g_handler = std::move(handler);
}
}  // namespace cobalt::menu_hooks

// Before the MULTIPLAYER row's text object is made (r5 its string ID).
void CobaltMainMenuLabel(PPCRegister& r5) {
  if (REXCVAR_GET(cobalt_menu_settings)) r5.u64 = kSettingsId;
}

// The string lookup: "PC SETTINGS" for our ID; true leaves through the
// function's epilogue with r3 the text.
bool CobaltStringLookup(PPCContext& context, uint8_t* /*base*/) {
  if (context.r4.u32 != kSettingsId) return false;
  const uint32_t label = Label();
  if (!label) return false;
  context.r3.u64 = label;
  return true;
}

// The MULTIPLAYER row selected: open the settings menu instead of the
// game's online check; true leaves the handler with r28 0 (nothing opened).
bool CobaltMainMenuSettings(PPCContext& context, uint8_t* /*base*/) {
  if (!REXCVAR_GET(cobalt_menu_settings)) return false;
  std::function<void()> handler;
  {
    std::lock_guard lock(g_mutex);
    handler = g_handler;
  }
  if (!handler) return false;
  REXLOG_INFO("Main menu: PC SETTINGS");
  handler();
  context.r28.u64 = 0;
  return true;
}
