#include "config.hpp"

#include <charconv>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>

namespace chotolink {
namespace {

// Parses a whole-string unsigned integer in [min, max]. Anything else —
// empty, signed, trailing junk, out of range — is a startup error.
unsigned parse_unsigned(const char* name, const char* value, unsigned min,
                        unsigned max) {
  const std::string text(value);
  unsigned parsed = 0;
  const auto* first = text.data();
  const auto* last = text.data() + text.size();
  const auto result = std::from_chars(first, last, parsed);
  if (result.ec != std::errc() || result.ptr != last || parsed < min ||
      parsed > max) {
    throw std::invalid_argument(std::string(name) + " must be a number between " +
                                std::to_string(min) + " and " +
                                std::to_string(max) + ", got \"" + text + "\"");
  }
  return parsed;
}

bool parse_bool(const char* name, const char* value) {
  const std::string text(value);
  if (text == "1" || text == "true" || text == "yes" || text == "on") {
    return true;
  }
  if (text == "0" || text == "false" || text == "no" || text == "off") {
    return false;
  }
  throw std::invalid_argument(std::string(name) +
                              " must be true or false, got \"" + text + "\"");
}

}  // namespace

Config load_config(const EnvLookup& env) {
  Config config;

  if (const char* port = env("PORT")) {
    config.port =
        static_cast<std::uint16_t>(parse_unsigned("PORT", port, 1, 65535));
  }

  if (const char* base_url = env("BASE_URL")) {
    config.base_url = base_url;
    while (config.base_url.size() > 1 && config.base_url.back() == '/') {
      config.base_url.pop_back();
    }
    if (config.base_url.rfind("http://", 0) != 0 &&
        config.base_url.rfind("https://", 0) != 0) {
      throw std::invalid_argument(
          std::string("BASE_URL must start with http:// or https://, got \"") +
          base_url + "\"");
    }
  }

  if (const char* db_path = env("DB_PATH")) {
    if (*db_path == '\0') {
      throw std::invalid_argument("DB_PATH must not be empty");
    }
    config.db_path = db_path;
  }

  if (const char* limit = env("CREATE_RATE_LIMIT")) {
    config.create_rate_limit =
        parse_unsigned("CREATE_RATE_LIMIT", limit, 1, 100000);
  }

  if (const char* limit = env("STATS_RATE_LIMIT")) {
    config.stats_rate_limit =
        parse_unsigned("STATS_RATE_LIMIT", limit, 1, 100000);
  }

  if (const char* trust_proxy = env("TRUST_PROXY")) {
    config.trust_proxy = parse_bool("TRUST_PROXY", trust_proxy);
  }

  if (const char* threads = env("THREADS")) {
    config.threads = parse_unsigned("THREADS", threads, 1, 1024);
  } else {
    config.threads = std::thread::hardware_concurrency();
    if (config.threads == 0) {
      config.threads = 1;
    }
  }

  return config;
}

}  // namespace chotolink
