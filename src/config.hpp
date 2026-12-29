#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace chotolink {

// Runtime configuration, read from environment variables only
// (REQUIREMENT.md section 11). CREATE_RATE_LIMIT arrives with Phase 3.
struct Config {
  std::uint16_t port = 8080;
  unsigned threads = 0;  // 0 means "hardware concurrency" (resolved at load)
  // Public base used to build short_url; no trailing slash.
  std::string base_url = "http://localhost:8080";
  std::string db_path = "./chotolink.db";
};

// Looks up an environment variable by name; returns nullptr when unset.
// Injected so tests can supply values without touching the real environment.
using EnvLookup = std::function<const char*(const char* name)>;

// Builds a Config from the environment. Throws std::invalid_argument with a
// human-readable message when a value is present but not usable, so the
// process fails fast at startup instead of misbehaving later.
Config load_config(const EnvLookup& env);

}  // namespace chotolink
