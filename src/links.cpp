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

std::string to_lower_ascii(std::string_view text) { return to_lower(text); }

std::optional<std::string> validate_alias(std::string_view alias,
                                          std::string& normalized) {
  normalized = to_lower(alias);
  if (normalized.size() < 3 || normalized.size() > 32) {
    return "Custom alias must be 3-32 characters.";
  }
  if (normalized.front() == '-' || normalized.back() == '-') {
    return "Custom alias must not start or end with a hyphen.";
  }
  if (normalized.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") !=
      std::string::npos) {
    return "Custom alias can only contain letters, digits, and hyphens.";
  }
  if (is_reserved_code(normalized)) {
    return "That alias is reserved. Please choose another.";
  }
  return std::nullopt;
}

namespace {

// Days since 1970-01-01 for a civil date (Howard Hinnant's algorithm), so
// expiry parsing never depends on the process timezone.
std::int64_t days_from_civil(int year, unsigned month, unsigned day) {
  year -= month <= 2;
  const int era = (year >= 0 ? year : year - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(year - era * 400);
  const unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return static_cast<std::int64_t>(era) * 146097 +
         static_cast<std::int64_t>(doe) - 719468;
}

bool parse_fixed_int(std::string_view text, std::size_t pos, std::size_t count,
                     int& value) {
  if (pos + count > text.size()) {
    return false;
  }
  value = 0;
  for (std::size_t i = 0; i < count; ++i) {
    const char c = text[pos + i];
    if (c < '0' || c > '9') {
      return false;
    }
    value = value * 10 + (c - '0');
  }
  return true;
}

}  // namespace

std::optional<std::int64_t> parse_iso8601(std::string_view text) {
  // YYYY-MM-DDTHH:MM:SS[.fraction](Z|+HH:MM|-HH:MM)
  int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
  if (text.size() < 20 || !parse_fixed_int(text, 0, 4, year) ||
      text[4] != '-' || !parse_fixed_int(text, 5, 2, month) ||
      text[7] != '-' || !parse_fixed_int(text, 8, 2, day) ||
      (text[10] != 'T' && text[10] != 't') ||
      !parse_fixed_int(text, 11, 2, hour) || text[13] != ':' ||
      !parse_fixed_int(text, 14, 2, minute) || text[16] != ':' ||
      !parse_fixed_int(text, 17, 2, second)) {
    return std::nullopt;
  }
  static constexpr std::array<int, 12> kDaysInMonth = {
      31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  if (month < 1 || month > 12 || day < 1 ||
      day > kDaysInMonth[static_cast<std::size_t>(month - 1)] +
                (month == 2 && leap ? 1 : 0) ||
      hour > 23 || minute > 59 || second > 60) {
    return std::nullopt;
  }
  std::size_t pos = 19;
  if (pos < text.size() && text[pos] == '.') {
    ++pos;
    const std::size_t start = pos;
    while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
      ++pos;
    }
    if (pos == start) {
      return std::nullopt;
    }
  }
  std::int64_t offset_seconds = 0;
  if (pos < text.size() && (text[pos] == 'Z' || text[pos] == 'z')) {
    ++pos;
  } else if (pos + 6 == text.size() &&
             (text[pos] == '+' || text[pos] == '-') && text[pos + 3] == ':') {
    int offset_hour = 0, offset_minute = 0;
    if (!parse_fixed_int(text, pos + 1, 2, offset_hour) ||
        !parse_fixed_int(text, pos + 4, 2, offset_minute) ||
        offset_hour > 14 || offset_minute > 59) {
      return std::nullopt;
    }
    offset_seconds = offset_hour * 3600 + offset_minute * 60;
    if (text[pos] == '-') {
      offset_seconds = -offset_seconds;
    }
    pos += 6;
  } else {
    return std::nullopt;
  }
  if (pos != text.size()) {
    return std::nullopt;
  }
  return days_from_civil(year, static_cast<unsigned>(month),
                         static_cast<unsigned>(day)) *
             86400 +
         hour * 3600 + minute * 60 + second - offset_seconds;
}

bool constant_time_equal(std::string_view a, std::string_view b) {
  // Lengths of hex hashes are not secret; the content comparison is what
  // must not short-circuit.
  if (a.size() != b.size()) {
    return false;
  }
  unsigned char diff = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    diff |= static_cast<unsigned char>(a[i]) ^
            static_cast<unsigned char>(b[i]);
  }
  return diff == 0;
}

}  // namespace chotolink
