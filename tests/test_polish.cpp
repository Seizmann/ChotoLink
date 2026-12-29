#include <catch2/catch_test_macros.hpp>
#include <ctime>
#include <filesystem>
#include <map>
#include <string>

#include "app.hpp"
#include "config.hpp"
#include "links.hpp"
#include "rate_limit.hpp"
#include "service.hpp"
#include "store.hpp"

namespace {

std::string temp_db_path(const std::string& name) {
  const auto path = std::filesystem::temp_directory_path() / name;
  std::filesystem::remove(path);
  std::filesystem::remove(path.string() + "-wal");
  std::filesystem::remove(path.string() + "-shm");
  return path.string();
}

std::int64_t now_epoch() {
  return static_cast<std::int64_t>(std::time(nullptr));
}

}  // namespace

TEST_CASE("alias validation normalizes and rejects bad aliases", "[alias]") {
  std::string normalized;
  CHECK_FALSE(chotolink::validate_alias("Niuna", normalized));
  CHECK(normalized == "niuna");
  CHECK_FALSE(chotolink::validate_alias("faridpur-bus2", normalized));
  CHECK(normalized == "faridpur-bus2");

  CHECK(chotolink::validate_alias("ab", normalized).has_value());
  CHECK(chotolink::validate_alias(std::string(33, 'a'), normalized)
            .has_value());
  CHECK(chotolink::validate_alias("-niuna", normalized).has_value());
  CHECK(chotolink::validate_alias("niuna-", normalized).has_value());
  CHECK(chotolink::validate_alias("niu na", normalized).has_value());
  CHECK(chotolink::validate_alias("niu_na", normalized).has_value());
  CHECK(chotolink::validate_alias("api", normalized).has_value());
  CHECK(chotolink::validate_alias("Healthz", normalized).has_value());
  CHECK(chotolink::validate_alias("admin", normalized).has_value());
}

TEST_CASE("iso8601 parsing handles Z, offsets, and rejects junk", "[expiry]") {
  CHECK(chotolink::parse_iso8601("1970-01-01T00:00:00Z") == 0);
  CHECK(chotolink::parse_iso8601("1970-01-01T06:00:00+06:00") == 0);
  CHECK(chotolink::parse_iso8601("1969-12-31T19:00:00-05:00") == 0);
  CHECK(chotolink::parse_iso8601("1970-01-01T00:00:00.500Z") == 0);
  // 2027-01-31T00:00:00Z, cross-checked against the civil calendar.
  CHECK(chotolink::parse_iso8601("2027-01-31T00:00:00Z") == 1801353600);
  CHECK(chotolink::parse_iso8601("2024-02-29T12:00:00Z").has_value());

  CHECK_FALSE(chotolink::parse_iso8601("2027-01-31").has_value());
  CHECK_FALSE(chotolink::parse_iso8601("2027-13-01T00:00:00Z").has_value());
  CHECK_FALSE(chotolink::parse_iso8601("2027-02-29T00:00:00Z").has_value());
  CHECK_FALSE(chotolink::parse_iso8601("2027-01-31 00:00:00Z").has_value());
  CHECK_FALSE(chotolink::parse_iso8601("2027-01-31T00:00:00").has_value());
  CHECK_FALSE(chotolink::parse_iso8601("not-a-date").has_value());
  CHECK_FALSE(chotolink::parse_iso8601("").has_value());
}

TEST_CASE("constant-time equality", "[token]") {
  CHECK(chotolink::constant_time_equal("abc", "abc"));
  CHECK_FALSE(chotolink::constant_time_equal("abc", "abd"));
  CHECK_FALSE(chotolink::constant_time_equal("abc", "abcd"));
  CHECK_FALSE(chotolink::constant_time_equal("", "a"));
}

TEST_CASE("rate limiter sliding window with injected clock", "[ratelimit]") {
  chotolink::RateLimiter limiter(3, 60);
  CHECK(limiter.allow("1.2.3.4", 1000).allowed);
  CHECK(limiter.allow("1.2.3.4", 1010).allowed);
  CHECK(limiter.allow("1.2.3.4", 1020).allowed);
  const auto denied = limiter.allow("1.2.3.4", 1030);
  CHECK_FALSE(denied.allowed);
  CHECK(denied.retry_after_seconds == 30);  // Oldest hit leaves at 1060.
  // A different IP has its own budget.
  CHECK(limiter.allow("5.6.7.8", 1030).allowed);
  // After the window slides past the oldest hit, requests pass again.
  CHECK(limiter.allow("1.2.3.4", 1061).allowed);
}

TEST_CASE("config reads rate limits and trust proxy", "[config]") {
  const auto env = [](std::map<std::string, std::string> values) {
    return [values = std::move(values)](const char* name) -> const char* {
      const auto it = values.find(name);
      return it == values.end() ? nullptr : it->second.c_str();
    };
  };
  const auto defaults = chotolink::load_config(env({}));
  CHECK(defaults.create_rate_limit == 10);
  CHECK(defaults.stats_rate_limit == 60);
  CHECK_FALSE(defaults.trust_proxy);

  const auto custom = chotolink::load_config(env(
      {{"CREATE_RATE_LIMIT", "2"}, {"TRUST_PROXY", "true"}}));
  CHECK(custom.create_rate_limit == 2);
  CHECK(custom.trust_proxy);
  CHECK_THROWS_AS(
      chotolink::load_config(env({{"CREATE_RATE_LIMIT", "0"}})),
      std::invalid_argument);
  CHECK_THROWS_AS(chotolink::load_config(env({{"TRUST_PROXY", "maybe"}})),
                  std::invalid_argument);
}

TEST_CASE("client ip honors proxy headers only when trusted", "[ratelimit]") {
  crow::request request;
  request.remote_ip_address = "10.0.0.1";
  request.add_header("CF-Connecting-IP", "203.0.113.9");
  request.add_header("X-Forwarded-For", "198.51.100.7, 10.0.0.1");
  CHECK(chotolink::client_ip(request, false) == "10.0.0.1");
  CHECK(chotolink::client_ip(request, true) == "203.0.113.9");

  crow::request forwarded_only;
  forwarded_only.remote_ip_address = "10.0.0.1";
  forwarded_only.add_header("X-Forwarded-For", "198.51.100.7, 10.0.0.1");
  CHECK(chotolink::client_ip(forwarded_only, true) == "198.51.100.7");
}

TEST_CASE("alias create, conflict, and case-insensitive resolve",
          "[integration]") {
  const std::string path = temp_db_path("chotolink-test-alias.db");
  chotolink::Store store(path);
  chotolink::LinkService service(store);

  const auto created = service.create_link(
      "https://example.com/niuna", std::string("niuna"), std::nullopt);
  REQUIRE(created.link.has_value());
  CHECK(created.link->code == "niuna");

  const auto duplicate = service.create_link(
      "https://example.com/other", std::string("niuna"), std::nullopt);
  CHECK_FALSE(duplicate.link.has_value());
  CHECK(duplicate.alias_taken);

  // Aliases resolve in any case; the stored code stays lowercase.
  for (const char* spelling : {"niuna", "Niuna", "NIUNA"}) {
    const auto resolved = service.resolve_and_count(spelling);
    REQUIRE(resolved.status == chotolink::ResolveStatus::kFound);
    CHECK(resolved.long_url == "https://example.com/niuna");
  }
  std::filesystem::remove(path);
}

TEST_CASE("generated codes stay case-sensitive", "[integration]") {
  const std::string path = temp_db_path("chotolink-test-case.db");
  chotolink::Store store(path);
  chotolink::LinkService service(store);

  // Insert a generated-style code directly so the case is known.
  const auto id = store.insert_link("AbC123", "https://example.com/case",
                                    chotolink::iso_now_utc(), std::nullopt,
                                    chotolink::sha256_hex("token"), false);
  REQUIRE(id.has_value());
  CHECK(service.resolve_and_count("AbC123").status ==
        chotolink::ResolveStatus::kFound);
  CHECK(service.resolve_and_count("abc123").status ==
        chotolink::ResolveStatus::kNotFound);
  CHECK(service.resolve_and_count("ABC123").status ==
        chotolink::ResolveStatus::kNotFound);
  std::filesystem::remove(path);
}

TEST_CASE("expiry stops redirects but stats stay readable",
          "[integration]") {
  const std::string path = temp_db_path("chotolink-test-expiry.db");
  chotolink::Store store(path);
  chotolink::LinkService service(store);

  const std::string past = chotolink::iso_now_utc(now_epoch() - 60);
  const auto expired = service.create_link("https://example.com/old",
                                           std::string("old-link"), past);
  REQUIRE(expired.link.has_value());
  CHECK(service.resolve_and_count("old-link").status ==
        chotolink::ResolveStatus::kExpired);
  const auto stats = service.stats("old-link");
  REQUIRE(stats.has_value());
  CHECK(stats->expires_at == past);

  const std::string future = chotolink::iso_now_utc(now_epoch() + 3600);
  const auto alive = service.create_link("https://example.com/new",
                                         std::string("new-link"), future);
  REQUIRE(alive.link.has_value());
  CHECK(alive.link->expires_at == future);
  CHECK(service.resolve_and_count("new-link").status ==
        chotolink::ResolveStatus::kFound);
  std::filesystem::remove(path);
}

TEST_CASE("stats shape, seven days, and live pending clicks",
          "[integration]") {
  const std::string path = temp_db_path("chotolink-test-stats.db");
  chotolink::Store store(path);
  chotolink::LinkService service(store);

  const auto created = service.create_link("https://example.com/stats",
                                           std::string("stats-me"),
                                           std::nullopt);
  REQUIRE(created.link.has_value());

  // No clicks yet: seven zero-filled Dhaka days ending today.
  auto stats = service.stats("STATS-ME");
  REQUIRE(stats.has_value());
  CHECK(stats->code == "stats-me");
  CHECK(stats->total_clicks == 0);
  CHECK_FALSE(stats->last_clicked_at.has_value());
  REQUIRE(stats->clicks_last_7_days.size() == 7);
  CHECK(stats->clicks_last_7_days.back().day ==
        chotolink::dhaka_day(now_epoch()));
  for (const auto& day : stats->clicks_last_7_days) {
    CHECK(day.clicks == 0);
  }

  // Clicks are visible in stats before the 5-second flush runs.
  service.resolve_and_count("stats-me");
  service.resolve_and_count("stats-me");
  stats = service.stats("stats-me");
  REQUIRE(stats.has_value());
  CHECK(stats->total_clicks == 2);
  CHECK(stats->clicks_last_7_days.back().clicks == 2);
  CHECK(stats->last_clicked_at.has_value());

  // And after flushing, the totals do not double-count.
  service.flush_clicks();
  stats = service.stats("stats-me");
  REQUIRE(stats.has_value());
  CHECK(stats->total_clicks == 2);
  CHECK(stats->clicks_last_7_days.back().clicks == 2);

  CHECK_FALSE(service.stats("missing").has_value());
  std::filesystem::remove(path);
}

TEST_CASE("delete needs the token and removes everything",
          "[integration]") {
  const std::string path = temp_db_path("chotolink-test-delete.db");
  chotolink::Store store(path);
  chotolink::LinkService service(store);

  const auto created = service.create_link("https://example.com/bye",
                                           std::string("bye-link"),
                                           std::nullopt);
  REQUIRE(created.link.has_value());
  service.resolve_and_count("bye-link");  // Pending click + cache entry.

  CHECK(service.delete_link("bye-link", "") ==
        chotolink::DeleteStatus::kForbidden);
  CHECK(service.delete_link("bye-link", "wrong-token") ==
        chotolink::DeleteStatus::kForbidden);
  CHECK(service.delete_link("missing", created.link->delete_token) ==
        chotolink::DeleteStatus::kNotFound);
  // Still alive after failed deletes.
  CHECK(service.resolve_and_count("bye-link").status ==
        chotolink::ResolveStatus::kFound);

  CHECK(service.delete_link("BYE-LINK", created.link->delete_token) ==
        chotolink::DeleteStatus::kDeleted);
  CHECK(service.resolve_and_count("bye-link").status ==
        chotolink::ResolveStatus::kNotFound);
  CHECK_FALSE(service.stats("bye-link").has_value());
  CHECK(service.delete_link("bye-link", created.link->delete_token) ==
        chotolink::DeleteStatus::kNotFound);
  std::filesystem::remove(path);
}

TEST_CASE("long-expired rows are cleaned up, recent ones kept",
          "[integration]") {
  const std::string path = temp_db_path("chotolink-test-cleanup.db");
  chotolink::Store store(path);
  const std::string long_ago = chotolink::iso_now_utc(now_epoch() - 40 * 86400);
  const std::string recent = chotolink::iso_now_utc(now_epoch() - 86400);
  REQUIRE(store.insert_link("ancient", "https://example.com/a",
                            chotolink::iso_now_utc(), long_ago,
                            chotolink::sha256_hex("t"), true));
  REQUIRE(store.insert_link("recent", "https://example.com/b",
                            chotolink::iso_now_utc(), recent,
                            chotolink::sha256_hex("t"), true));
  const std::string cutoff = chotolink::iso_now_utc(now_epoch() - 30 * 86400);
  CHECK(store.delete_expired_before(cutoff) == 1);
  CHECK_FALSE(store.find_by_code("ancient").has_value());
  CHECK(store.find_by_code("recent").has_value());
  std::filesystem::remove(path);
}
