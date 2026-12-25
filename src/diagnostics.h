// Cobalt Shift - Forza Motorsport 3 on ShiftGlue
//
// Named diagnostic events and optional session JSONL event file.

#pragma once

#include <filesystem>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace cobalt::diagnostics {

void Initialize(const std::filesystem::path& user_root);
const std::string& SessionId();
std::filesystem::path LogsDir();

using Field = std::pair<std::string_view, std::string>;
void RecordEvent(std::string_view event, std::initializer_list<Field> fields = {});
void RecordEvent(std::string_view event, std::span<const Field> fields);

}  // namespace cobalt::diagnostics
