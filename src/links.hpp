#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace chotolink {

// Words that can never be a generated code (REQUIREMENT.md section 6), so a
// short link can never shadow a real route or a future page.
bool is_reserved_code(std::string_view code);

// Generates a random base62 code of the given length using OpenSSL's
// RAND_bytes (the operating system's CSPRNG). Reserved words are re-rolled.
std::string generate_code(std::size_t length);

// A fresh delete token: 32 random bytes, base64url-encoded (43 characters).
// Shown to the creator once; only its SHA-256 hash is stored.
std::string generate_delete_token();

// Lowercase hex SHA-256 of the input, via OpenSSL.
std::string sha256_hex(std::string_view input);

// Validates a candidate long URL (REQUIREMENT.md section 9): http/https
// only, at most 2048 characters, no embedded credentials, no whitespace,
// and not pointing back at this service (redirect loops). `own_host` is the
// host of BASE_URL; choto.vabobd.top is always rejected too. Returns an
// error message, or std::nullopt when the URL is acceptable.
std::optional<std::string> validate_url(std::string_view url,
                                        std::string_view own_host);

// Extracts the lowercase host (without port) from an http/https URL, or an
// empty string when there is none. Used for BASE_URL loop checks.
std::string url_host(std::string_view url);

// Current time as ISO 8601 UTC, e.g. 2026-12-29T06:00:00Z.
std::string iso_now_utc(std::int64_t epoch_seconds);
std::string iso_now_utc();

// The Asia/Dhaka calendar day (YYYY-MM-DD) for a Unix timestamp. Bangladesh
// is UTC+6 year-round (no daylight saving), so this is a fixed offset.
std::string dhaka_day(std::int64_t epoch_seconds);

// Lowercases ASCII letters; used for case-insensitive alias handling.
std::string to_lower_ascii(std::string_view text);

// Validates a custom alias (REQUIREMENT.md section 6): 3-32 characters of
// lowercase letters, digits, and hyphens, never starting or ending with a
// hyphen, never a reserved word. Input is case-insensitive: "Niuna" is
// accepted and stored as "niuna". On success returns std::nullopt and sets
// `normalized` to the stored form; on failure returns an error message.
std::optional<std::string> validate_alias(std::string_view alias,
                                          std::string& normalized);

// Parses an ISO 8601 timestamp ("2027-01-31T00:00:00Z", offsets like
// +06:00 and fractional seconds accepted) to Unix epoch seconds.
// Returns std::nullopt for anything malformed or out of range.
std::optional<std::int64_t> parse_iso8601(std::string_view text);

// Constant-time string equality for comparing delete-token hashes, so the
// comparison does not leak how much of a guess was correct.
bool constant_time_equal(std::string_view a, std::string_view b);

}  // namespace chotolink
