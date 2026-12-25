#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>

#define CHECK(cond)                                                                           \
  do {                                                                                        \
    if (!(cond)) {                                                                            \
      std::fprintf(stderr, "CHECK FAILED (%s:%d): %s\n", __FILE__, __LINE__, #cond);          \
      std::exit(1);                                                                           \
    }                                                                                         \
  } while (0)

namespace {

std::string Trim(std::string s) {
  auto is_ws = [](unsigned char c) { return std::isspace(c) != 0; };
  while (!s.empty() && is_ws(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
  while (!s.empty() && is_ws(static_cast<unsigned char>(s.back()))) s.pop_back();
  return s;
}

struct ParsedSymbols {
  std::string title_id;
  std::string version;
  std::unordered_map<std::string, uint32_t> symbols;
  std::unordered_map<std::string, int64_t> offsets;
  bool has_error = false;
  std::string error_msg;
};

ParsedSymbols ParseFm3SymbolsToml(const std::string& content) {
  ParsedSymbols out{};
  std::istringstream iss(content);
  std::string line;
  std::string section;
  int lineno = 0;
  while (std::getline(iss, line)) {
    ++lineno;
    // Strip inline comments outside quotes.
    bool in_q = false;
    for (size_t i = 0; i < line.size(); ++i) {
      if (line[i] == '"') in_q = !in_q;
      if (!in_q && line[i] == '#') {
        line.resize(i);
        break;
      }
    }
    line = Trim(line);
    if (line.empty()) continue;
    if (line.front() == '[' && line.back() == ']') {
      section = Trim(line.substr(1, line.size() - 2));
      continue;
    }
    const size_t eq = line.find('=');
    if (eq == std::string::npos) {
      out.has_error = true;
      out.error_msg = "malformed line " + std::to_string(lineno);
      return out;
    }
    std::string key = Trim(line.substr(0, eq));
    std::string val = Trim(line.substr(eq + 1));
    if (key.size() >= 2 && key.front() == '"' && key.back() == '"') {
      key = key.substr(1, key.size() - 2);
    }
    if (section.empty()) {
      if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
        val = val.substr(1, val.size() - 2);
      }
      if (key == "title_id") out.title_id = val;
      if (key == "version") out.version = val;
    } else if (section == "symbols") {
      char* end = nullptr;
      const unsigned long long addr = std::strtoull(val.c_str(), &end, 0);
      if (!end || *end != '\0' || addr < 0x82000000ull || addr >= 0x84000000ull ||
          (addr & 3ull) != 0ull) {
        out.has_error = true;
        out.error_msg = "invalid FM3 symbol address for '" + key + "': " + val;
        return out;
      }
      if (!out.symbols.emplace(key, static_cast<uint32_t>(addr)).second) {
        out.has_error = true;
        out.error_msg = "duplicate symbol key: " + key;
        return out;
      }
    } else if (section == "offsets") {
      char* end = nullptr;
      const long long off = std::strtoll(val.c_str(), &end, 0);
      if (!end || *end != '\0') {
        out.has_error = true;
        out.error_msg = "invalid offset for '" + key + "': " + val;
        return out;
      }
      if (!out.offsets.emplace(key, static_cast<int64_t>(off)).second) {
        out.has_error = true;
        out.error_msg = "duplicate offset key: " + key;
        return out;
      }
    }
  }
  return out;
}

void TestRealFm3SymbolsFile() {
  std::ifstream ifs(COBALT_SYMBOLS_PATH);
  CHECK(ifs.good());
  std::ostringstream ss;
  ss << ifs.rdbuf();
  const ParsedSymbols parsed = ParseFm3SymbolsToml(ss.str());
  CHECK(!parsed.has_error);
  CHECK(parsed.title_id == "4D53084D");
  CHECK(parsed.version == "0.0.0.8");
  CHECK(parsed.symbols.size() >= 60u);
  CHECK(parsed.offsets.size() >= 80u);

  // Spot-check critical verified FM3 UC v0.0.0.8 addresses from RE dossiers #23, #25, #26.
  CHECK(parsed.symbols.at("pose_ring.singleton") == 0x82C78D50u);
  CHECK(parsed.symbols.at("pose_ring.commit_sim_step") == 0x828035F8u);
  CHECK(parsed.symbols.at("lighting.main_const_uploader") == 0x827BA1A8u);
  CHECK(parsed.symbols.at("lighting.shadow_gen_singleton") == 0x82C40EECu);
  CHECK(parsed.symbols.at("pvs.sort_render_buckets") == 0x8284A370u);
  CHECK(parsed.symbols.at("scoring.manager_singleton") == 0x82C21100u);
  CHECK(parsed.symbols.at("scoring.race_manager_singleton") == 0x82C2111Cu);
  CHECK(parsed.symbols.at("scoring.end_cond_num_laps_vtable") == 0x82016994u);
  CHECK(parsed.symbols.at("gauge.setup_car_dash") == 0x82238D90u);
  CHECK(parsed.symbols.at("mirror.init_rt") == 0x827FC5E0u);
  CHECK(parsed.symbols.at("audio.engine_singleton") == 0x82C78CDCu);
  CHECK(parsed.symbols.at("audio.fmod_xaudio_submit") == 0x821E5FA8u);

  // Spot-check critical verified offsets.
  CHECK(parsed.offsets.at("car.dynamics") == 11152);
  CHECK(parsed.offsets.at("car.media_name") == 11892);
  CHECK(parsed.offsets.at("car.digital_gauge_tex") == 13964);
  CHECK(parsed.offsets.at("dynamics.local_origin_offset") == -2064);
  CHECK(parsed.offsets.at("dynamics.wheels") == 3440);
  CHECK(parsed.offsets.at("dynamics.wheel_stride") == 1040);
  CHECK(parsed.offsets.at("wheel.slip_ratio") == 512);
  CHECK(parsed.offsets.at("wheel.slip_angle") == 536);
  CHECK(parsed.offsets.at("car_model.digital_gauge_tex") == 15460);
  CHECK(parsed.offsets.at("car_score.car_ptr") == 16);
  CHECK(parsed.offsets.at("audio_engine.category_table") == 1024);
  CHECK(parsed.offsets.at("audio_engine.game_ui") == 1084);
}

void TestNegativeControlRejectsBadSymbols() {
  // Out-of-range address (not in FM3 Xbox 360 XEX virtual image).
  const auto bad_range = ParseFm3SymbolsToml("[symbols]\n\"bad.addr\" = 0x10000000\n");
  CHECK(bad_range.has_error);

  // Unaligned PPC address.
  const auto bad_align = ParseFm3SymbolsToml("[symbols]\n\"bad.align\" = 0x828035F9\n");
  CHECK(bad_align.has_error);

  // Duplicate key.
  const auto bad_dup =
      ParseFm3SymbolsToml("[symbols]\n\"dup.sym\" = 0x828035F8\n\"dup.sym\" = 0x828035FC\n");
  CHECK(bad_dup.has_error);
}

}  // namespace

int main() {
  TestRealFm3SymbolsFile();
  TestNegativeControlRejectsBadSymbols();
  return 0;
}
