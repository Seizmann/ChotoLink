#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace chotolink {

// Runtime configuration, read from environment variables only
// (REQUIREMENT.md section 11).
struct Config {
  std::uint16_t port = 8080;
  unsigned threads = 0;  // 0 means "hardware concurrency" (resolved at load)
  // Public base used to build short_url; no trailing slash.
  std::string base_url = "http://localhost:8080";
  std::string db_path = "./chotolink.db";
  // Per-IP link creations per minute (REQUIREMENT.md section 9).
  unsigned create_rate_limit = 10;
  // Per-IP stats + delete requests per minute, one shared budget.
  unsigned stats_rate_limit = 60;
  // When true, the client IP for rate limiting is read from
  // CF-Connecting-IP / X-Forwarded-For (set this only behind a trusted
  // proxy such as Cloudflare Tunnel; otherwise clients could spoof it).
  bool trust_proxy = false;
};

// Looks up an environment variable by name; returns nullptr when unset.
// Injected so tests can supply values without touching the real environment.
using EnvLookup = std::function<const char*(const char* name)>;

// Builds a Config from the environment. Throws std::invalid_argument with a
// human-readable message when a value is present but not usable, so the
// process fails fast at startup instead of misbehaving later.
Config load_config(const EnvLookup& env);

}  // namespace chotolink
