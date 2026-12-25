#include "diagnostics.h"

#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#else
#include <unistd.h>
#endif

#include <rex/filesystem.h>
#include <rex/logging.h>

namespace cobalt::diagnostics {
namespace {

std::filesystem::path g_logs;
std::filesystem::path g_event_path;
std::string g_session_id;
std::mutex g_event_mutex;

std::string UtcTimestamp(bool filename_safe) {
  const auto time = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm utc{};
#if defined(_WIN32)
  gmtime_s(&utc, &time);
#else
  gmtime_r(&time, &utc);
#endif
  std::ostringstream stream;
  stream << std::put_time(&utc, filename_safe ? "%Y%m%dT%H%M%SZ" : "%Y-%m-%dT%H:%M:%SZ");
  return stream.str();
}

std::string JsonEscape(std::string_view value) {
  std::string escaped;
  escaped.reserve(value.size() + 8);
  constexpr char hex[] = "0123456789ABCDEF";
  for (const unsigned char c : value) {
    switch (c) {
      case '"': escaped += "\\\""; break;
      case '\\': escaped += "\\\\"; break;
      case '\n': escaped += "\\n"; break;
      case '\r': escaped += "\\r"; break;
      case '\t': escaped += "\\t"; break;
      default:
        if (c < 0x20) {
          escaped += "\\u00";
          escaped += hex[c >> 4];
          escaped += hex[c & 0x0F];
        } else {
          escaped += char(c);
        }
    }
  }
  return escaped;
}

uint64_t ThreadId() {
#if defined(_WIN32)
  return GetCurrentThreadId();
#else
  return static_cast<uint64_t>(getpid());
#endif
}

}  // namespace

void Initialize(const std::filesystem::path& user_root) {
  std::lock_guard lock(g_event_mutex);
  if (!g_session_id.empty()) return;
  g_session_id = UtcTimestamp(true) + "-p" + std::to_string(
#if defined(_WIN32)
                                                 GetCurrentProcessId()
#else
                                                 getpid()
#endif
                                             );
  g_logs = user_root / "logs";
  std::error_code error;
  std::filesystem::create_directories(g_logs, error);
  g_event_path = g_logs / (g_session_id + ".jsonl");
}

const std::string& SessionId() { return g_session_id; }

std::filesystem::path LogsDir() { return g_logs.empty() ? std::filesystem::path("logs") : g_logs; }

void RecordEvent(std::string_view event, std::initializer_list<Field> fields) {
  RecordEvent(event, std::span<const Field>(fields.begin(), fields.size()));
}

void RecordEvent(std::string_view event, std::span<const Field> fields) {
  std::ostringstream json;
  json << "{\"schema\":1,\"utc\":\"" << UtcTimestamp(false) << "\",\"session\":\""
       << JsonEscape(g_session_id) << "\",\"event\":\"" << JsonEscape(event) << "\",\"tid\":\""
       << ThreadId() << '"';
  for (const auto& [key, value] : fields) {
    json << ",\"" << JsonEscape(key) << "\":\"" << JsonEscape(value) << '"';
  }
  json << '}';
  const std::string line = json.str();
  REXLOG_INFO("event {}", line);
  std::lock_guard lock(g_event_mutex);
  if (!g_event_path.empty()) {
    std::ofstream out(g_event_path, std::ios::app);
    if (out) {
      out << line << '\n';
    }
  }
}

}  // namespace cobalt::diagnostics
