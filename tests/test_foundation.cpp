#include <catch2/catch_test_macros.hpp>
#include <map>
#include <stdexcept>
#include <string>

#include "app.hpp"
#include "config.hpp"

namespace {

// Builds an EnvLookup backed by a fixed map, so tests never depend on the
// real process environment.
chotolink::EnvLookup fake_env(std::map<std::string, std::string> values) {
  return [values = std::move(values)](const char* name) -> const char* {
    const auto it = values.find(name);
    return it == values.end() ? nullptr : it->second.c_str();
  };
}

}  // namespace

TEST_CASE("config defaults when nothing is set", "[config]") {
  const auto config = chotolink::load_config(fake_env({}));
  CHECK(config.port == 8080);
  CHECK(config.threads >= 1);
}

TEST_CASE("config reads PORT and THREADS", "[config]") {
  const auto config =
      chotolink::load_config(fake_env({{"PORT", "9090"}, {"THREADS", "4"}}));
  CHECK(config.port == 9090);
  CHECK(config.threads == 4);
}

TEST_CASE("config rejects unusable values", "[config]") {
  CHECK_THROWS_AS(chotolink::load_config(fake_env({{"PORT", "abc"}})),
                  std::invalid_argument);
  CHECK_THROWS_AS(chotolink::load_config(fake_env({{"PORT", "0"}})),
                  std::invalid_argument);
  CHECK_THROWS_AS(chotolink::load_config(fake_env({{"PORT", "65536"}})),
                  std::invalid_argument);
  CHECK_THROWS_AS(chotolink::load_config(fake_env({{"PORT", "8080x"}})),
                  std::invalid_argument);
  CHECK_THROWS_AS(chotolink::load_config(fake_env({{"THREADS", "0"}})),
                  std::invalid_argument);
  CHECK_THROWS_AS(chotolink::load_config(fake_env({{"THREADS", "-2"}})),
                  std::invalid_argument);
}

TEST_CASE("health payload reports ok", "[health]") {
  const auto payload = chotolink::health_payload();
  const std::string dumped = payload.dump();
  CHECK(dumped.find("\"status\":\"ok\"") != std::string::npos);
  CHECK(dumped.find("\"service\":\"chotolink\"") != std::string::npos);
}
