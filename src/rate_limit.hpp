#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>

namespace chotolink {

struct RateLimitDecision {
  bool allowed = true;
  // Seconds until the oldest request in the window leaves it; only
  // meaningful when allowed is false. Sent as the Retry-After header.
  std::int64_t retry_after_seconds = 0;
};

// Per-key sliding-window rate limiter (REQUIREMENT.md section 9). Keys are
// client IPs. The clock is injected as epoch seconds so unit tests are
// deterministic; the HTTP layer passes the current time.
//
// Memory stays bounded: expired timestamps are dropped on every call for
// that key, empty keys are erased, and when the map grows past a threshold
// a sweep removes every key whose window has fully expired.
class RateLimiter {
 public:
  RateLimiter(unsigned limit, std::int64_t window_seconds = 60)
      : limit_(limit), window_seconds_(window_seconds) {}

  RateLimitDecision allow(const std::string& key, std::int64_t now_seconds);

 private:
  void sweep(std::int64_t now_seconds);

  unsigned limit_;
  std::int64_t window_seconds_;
  std::mutex mutex_;
  std::unordered_map<std::string, std::deque<std::int64_t>> hits_;
};

}  // namespace chotolink
