#pragma once
#include <cstdint>
#include <fstream>
#include <string>
#include <unordered_map>

namespace brindco {

// A tiny, zero-dependency "key = value" config reader. Lines are "key = value"; '#' starts
// a comment; blank lines are ignored. Deliberately not TOML/JSON — enough to load risk
// limits and engine settings from a file with no external library.
class KeyValueConfig {
 public:
  bool load(const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    std::string line;
    while (std::getline(f, line)) {
      const std::string s = trim(strip_comment(line));
      if (s.empty()) continue;
      const auto eq = s.find('=');
      if (eq == std::string::npos) continue;
      const std::string key = trim(s.substr(0, eq));
      const std::string val = trim(s.substr(eq + 1));
      if (!key.empty()) kv_[key] = val;
    }
    return true;
  }

  void set(const std::string& k, const std::string& v) { kv_[k] = v; }
  bool has(const std::string& k) const { return kv_.find(k) != kv_.end(); }

  std::string get_string(const std::string& k, const std::string& def = "") const {
    const auto it = kv_.find(k);
    return it == kv_.end() ? def : it->second;
  }
  std::int64_t get_i64(const std::string& k, std::int64_t def) const {
    const auto it = kv_.find(k);
    if (it == kv_.end() || it->second.empty()) return def;
    try {
      return std::stoll(it->second);
    } catch (...) {
      return def;
    }
  }
  double get_double(const std::string& k, double def) const {
    const auto it = kv_.find(k);
    if (it == kv_.end() || it->second.empty()) return def;
    try {
      return std::stod(it->second);
    } catch (...) {
      return def;
    }
  }

 private:
  static std::string strip_comment(const std::string& s) {
    const auto p = s.find('#');
    return p == std::string::npos ? s : s.substr(0, p);
  }
  static std::string trim(const std::string& s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    const auto e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
  }

  std::unordered_map<std::string, std::string> kv_;
};

}  // namespace brindco
