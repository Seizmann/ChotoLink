#include "links.hpp"

#include <openssl/rand.h>
#include <openssl/sha.h>

#include <array>
#include <cctype>
#include <ctime>
#include <stdexcept>
#include <vector>

namespace chotolink {
namespace {

constexpr std::string_view kBase62 =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

std::vector<unsigned char> random_bytes(std::size_t count) {
  std::vector<unsigned char> bytes(count);
  if (RAND_bytes(bytes.data(), static_cast<int>(count)) != 1) {
    throw std::runtime_error("secure random generation failed");
  }
  return bytes;
}

std::string to_lower(std::string_view text) {
  std::string lowered(text);
  for (char& c : lowered) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return lowered;
}

bool starts_with_ci(std::string_view text, std::string_view prefix) {
  return text.size() >= prefix.size() &&
         to_lower(text.substr(0, prefix.size())) == to_lower(prefix);
}

// The authority (host[:port]) part of an http/https URL, or empty.
std::string_view authority_of(std::string_view url) {
  const auto scheme_end = url.find("://");
  if (scheme_end == std::string_view::npos) {
    return {};
  }
  const auto rest = url.substr(scheme_end + 3);
  const auto end = rest.find_first_of("/?#");
  return rest.substr(0, end);
}

}  // namespace

bool is_reserved_code(std::string_view code) {
  static constexpr std::array<std::string_view, 14> kReserved = {
      "api",    "healthz", "stats",   "admin",  "login",   "signup", "about",
      "help",   "terms",   "privacy", "static", "assets",  "favicon.ico",
      "robots.txt"};
  const std::string lowered = to_lower(code);
  for (const auto word : kReserved) {
    if (lowered == word) {
      return true;
    }
  }
  return false;
}

std::string generate_code(std::size_t length) {
  // Rejection sampling: 248 = 62 * 4 is the largest multiple of 62 that fits
  // in a byte, so bytes below it map to base62 characters without bias.
  while (true) {
    std::string code;
    code.reserve(length);
    while (code.size() < length) {
      for (const unsigned char byte : random_bytes(length * 2)) {
        if (byte < 248 && code.size() < length) {
          code += kBase62[byte % 62];
        }
      }
    }
    if (!is_reserved_code(code)) {
      return code;
    }
  }
}

std::string generate_delete_token() {
  static constexpr std::string_view kBase64Url =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  const auto bytes = random_bytes(32);
  std::string token;
  token.reserve(43);
  for (std::size_t i = 0; i < bytes.size(); i += 3) {
    const std::uint32_t chunk =
        (static_cast<std::uint32_t>(bytes[i]) << 16) |
        (i + 1 < bytes.size() ? static_cast<std::uint32_t>(bytes[i + 1]) << 8
                              : 0) |
        (i + 2 < bytes.size() ? bytes[i + 2] : 0);
    token += kBase64Url[(chunk >> 18) & 63];
    token += kBase64Url[(chunk >> 12) & 63];
    if (i + 1 < bytes.size()) {
      token += kBase64Url[(chunk >> 6) & 63];
    }
    if (i + 2 < bytes.size()) {
      token += kBase64Url[chunk & 63];
    }
  }
  return token;
}

std::string sha256_hex(std::string_view input) {
  std::array<unsigned char, SHA256_DIGEST_LENGTH> digest{};
  SHA256(reinterpret_cast<const unsigned char*>(input.data()), input.size(),
         digest.data());
  static constexpr std::string_view kHex = "0123456789abcdef";
  std::string hex;
  hex.reserve(digest.size() * 2);
  for (const unsigned char byte : digest) {
    hex += kHex[byte >> 4];
    hex += kHex[byte & 15];
  }
  return hex;
}

std::string url_host(std::string_view url) {
  std::string_view authority = authority_of(url);
  if (const auto at = authority.rfind('@'); at != std::string_view::npos) {
    authority = authority.substr(at + 1);
  }
  if (const auto colon = authority.rfind(':');
      colon != std::string_view::npos &&
      authority.find(']') == std::string_view::npos) {
    authority = authority.substr(0, colon);
  }
  return to_lower(authority);
}

std::optional<std::string> validate_url(std::string_view url,
                                        std::string_view own_host) {
  if (url.empty()) {
    return "URL is required.";
  }
  if (url.size() > 2048) {
    return "URL is too long (maximum 2048 characters).";
  }
  for (const char c : url) {
    if (static_cast<unsigned char>(c) <= ' ' || c == 0x7f) {
      return "URL must not contain spaces or control characters.";
    }
  }
  if (!starts_with_ci(url, "http://") && !starts_with_ci(url, "https://")) {
    return "Only http:// and https:// URLs can be shortened.";
  }
  const std::string_view authority = authority_of(url);
  if (authority.empty()) {
    return "URL must include a host, e.g. https://example.com/page.";
  }
  if (authority.find('@') != std::string_view::npos) {
    return "URLs with embedded credentials cannot be shortened.";
  }
  // Host part: letters, digits, dots, hyphens (or a bracketed IPv6 literal),
  // with an optional numeric port.
  std::string_view host = authority;
  if (const auto colon = authority.rfind(':');
      colon != std::string_view::npos &&
      authority.find(']') == std::string_view::npos) {
    host = authority.substr(0, colon);
    const std::string_view port = authority.substr(colon + 1);
    if (port.empty() ||
        port.find_first_not_of("0123456789") != std::string_view::npos) {
      return "URL port must be a number.";
    }
  }
  const bool bracketed =
      host.size() > 2 && host.front() == '[' && host.back() == ']';
  if (!bracketed &&
      (host.empty() || host.front() == '.' || host.front() == '-' ||
       host.find_first_not_of(
           "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") !=
           std::string_view::npos)) {
    return "URL host looks invalid.";
  }
  const std::string lowered_host = to_lower(host);
  if (lowered_host == "choto.vabobd.top" ||
      (!own_host.empty() && lowered_host == to_lower(own_host))) {
    return "That link already points at ChotoLink itself.";
  }
  return std::nullopt;
}

std::string iso_now_utc(std::int64_t epoch_seconds) {
  const std::time_t time = static_cast<std::time_t>(epoch_seconds);
  std::tm utc{};
  gmtime_r(&time, &utc);
  std::array<char, 32> buffer{};
  std::strftime(buffer.data(), buffer.size(), "%Y-%m-%dT%H:%M:%SZ", &utc);
  return buffer.data();
}

std::string iso_now_utc() {
  return iso_now_utc(static_cast<std::int64_t>(std::time(nullptr)));
}

std::string dhaka_day(std::int64_t epoch_seconds) {
  constexpr std::int64_t kDhakaOffsetSeconds = 6 * 60 * 60;
  const std::time_t time =
      static_cast<std::time_t>(epoch_seconds + kDhakaOffsetSeconds);
  std::tm dhaka{};
  gmtime_r(&time, &dhaka);
  std::array<char, 16> buffer{};
  std::strftime(buffer.data(), buffer.size(), "%Y-%m-%d", &dhaka);
  return buffer.data();
}

}  // namespace chotolink
