#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>

#include "links.hpp"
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

}  // namespace

TEST_CASE("generated codes are base62 of the requested length", "[codes]") {
  for (int i = 0; i < 200; ++i) {
    const std::string code = chotolink::generate_code(6);
    REQUIRE(code.size() == 6);
    CHECK(code.find_first_not_of(
              "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") ==
          std::string::npos);
    CHECK_FALSE(chotolink::is_reserved_code(code));
  }
  CHECK(chotolink::generate_code(7).size() == 7);
}

TEST_CASE("reserved words are recognized case-insensitively", "[codes]") {
  CHECK(chotolink::is_reserved_code("api"));
  CHECK(chotolink::is_reserved_code("Healthz"));
  CHECK(chotolink::is_reserved_code("favicon.ico"));
  CHECK_FALSE(chotolink::is_reserved_code("niuna"));
  CHECK_FALSE(chotolink::is_reserved_code("aB3xY9"));
}

TEST_CASE("delete tokens are 43-char base64url and unique", "[token]") {
  const std::string first = chotolink::generate_delete_token();
  const std::string second = chotolink::generate_delete_token();
  CHECK(first.size() == 43);
  CHECK(first.find_first_not_of(
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") ==
        std::string::npos);
  CHECK(first != second);
}

TEST_CASE("sha256 matches known vectors", "[sha256]") {
  CHECK(chotolink::sha256_hex("") ==
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK(chotolink::sha256_hex("abc") ==
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(chotolink::sha256_hex(std::string(1000000, 'a')) ==
        "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST_CASE("url validation accepts ordinary links", "[url]") {
  CHECK_FALSE(chotolink::validate_url("https://example.com/a/very/long/path",
                                      "localhost"));
  CHECK_FALSE(
      chotolink::validate_url("http://sub.example.co.uk:8080/x?y=1#z", ""));
  CHECK_FALSE(chotolink::validate_url("HTTPS://EXAMPLE.COM/Path", ""));
}

TEST_CASE("url validation rejects dangerous or broken links", "[url]") {
  const std::string own = "choto.example.com";
  CHECK(chotolink::validate_url("", own).has_value());
  CHECK(chotolink::validate_url("example.com/no-scheme", own).has_value());
  CHECK(chotolink::validate_url("javascript:alert(1)", own).has_value());
  CHECK(chotolink::validate_url("ftp://example.com/file", own).has_value());
  CHECK(chotolink::validate_url("https://user:pass@example.com/", own)
            .has_value());
  CHECK(chotolink::validate_url("https://example.com/has space", own)
            .has_value());
  CHECK(chotolink::validate_url("https:///no-host", own).has_value());
  CHECK(chotolink::validate_url("https://example.com:abc/", own).has_value());
  CHECK(chotolink::validate_url("https://choto.vabobd.top/abc", own)
            .has_value());
  CHECK(chotolink::validate_url("https://choto.example.com/abc", own)
            .has_value());
  CHECK(chotolink::validate_url(
            "https://example.com/" + std::string(2048, 'a'), own)
            .has_value());
}

TEST_CASE("dhaka day buckets use UTC+6", "[time]") {
  // 1970-01-01T00:00:00Z is 06:00 in Dhaka, same calendar day.
  CHECK(chotolink::dhaka_day(0) == "1970-01-01");
  // 1970-01-01T18:00:00Z is already 1970-01-02 in Dhaka.
  CHECK(chotolink::dhaka_day(18 * 3600) == "1970-01-02");
  CHECK(chotolink::iso_now_utc(0) == "1970-01-01T00:00:00Z");
}

TEST_CASE("create, redirect, and click flush against a temp database",
          "[integration]") {
  const std::string path = temp_db_path("chotolink-test-core.db");
  std::string code;
  {
    chotolink::Store store(path);
    chotolink::LinkService service(store);

    const auto result = service.create_link(
        "https://example.com/a/very/long/path", std::nullopt, std::nullopt);
    REQUIRE(result.link.has_value());
    const auto& created = *result.link;
    code = created.code;
    CHECK(code.size() == 6);
    CHECK(created.delete_token.size() == 43);

    // Redirects resolve (first from cache, populated at creation) and each
    // one counts a click.
    for (int i = 0; i < 3; ++i) {
      const auto target = service.resolve_and_count(code);
      REQUIRE(target.status == chotolink::ResolveStatus::kFound);
      CHECK(target.long_url == "https://example.com/a/very/long/path");
    }
    CHECK(service.resolve_and_count("nope99").status ==
          chotolink::ResolveStatus::kNotFound);

    service.flush_clicks();
    const auto stored = store.find_by_code(code);
    REQUIRE(stored.has_value());
    CHECK(stored->total_clicks == 3);
  }

  // A fresh process view: the link and its click total persisted, and the
  // redirect now resolves through a cache miss into SQLite.
  {
    chotolink::Store store(path);
    chotolink::LinkService service(store);
    const auto target = service.resolve_and_count(code);
    REQUIRE(target.status == chotolink::ResolveStatus::kFound);
    CHECK(target.long_url == "https://example.com/a/very/long/path");
    service.flush_clicks();
    const auto stored = store.find_by_code(code);
    REQUIRE(stored.has_value());
    CHECK(stored->total_clicks == 4);
  }
  std::filesystem::remove(path);
}
