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

}  // namespace

Config load_config(const EnvLookup& env) {
  Config config;

  if (const char* port = env("PORT")) {
    config.port =
        static_cast<std::uint16_t>(parse_unsigned("PORT", port, 1, 65535));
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
