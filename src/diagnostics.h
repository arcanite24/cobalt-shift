// Cobalt Shift - Forza Motorsport 3 on ShiftGlue
//
// Named events from the host UI and the settings menu (carried from Lavender
// Shift): what was opened and changed, so a log shows what happened just
// before a problem. Lavender also keeps them in a session event file; Cobalt
// writes them to the log only.

#pragma once

#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

#include <rex/logging.h>

namespace cobalt::diagnostics {

using Field = std::pair<std::string_view, std::string>;

inline void RecordEvent(std::string_view event, std::initializer_list<Field> fields = {}) {
  std::string line;
  for (const auto& [name, value] : fields) {
    line += (line.empty() ? "" : " ") + std::string(name) + "=" + value;
  }
  REXLOG_INFO("event {} {}", event, line);
}

}  // namespace cobalt::diagnostics
