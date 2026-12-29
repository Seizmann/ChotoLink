#include "rate_limit.hpp"

#include <algorithm>

namespace chotolink {
namespace {

// Above this many tracked keys, sweep expired ones so a flood of distinct
// IPs cannot grow the map without bound.
constexpr std::size_t kSweepThreshold = 10000;

}  // namespace

RateLimitDecision RateLimiter::allow(const std::string& key,
                                     std::int64_t now_seconds) {
  std::lock_guard lock(mutex_);
  if (hits_.size() > kSweepThreshold) {
    sweep(now_seconds);
  }
  auto& window = hits_[key];
  while (!window.empty() && window.front() <= now_seconds - window_seconds_) {
    window.pop_front();
  }
  if (window.size() >= limit_) {
    const std::int64_t retry =
        window.front() + window_seconds_ - now_seconds;
    return RateLimitDecision{false, std::max<std::int64_t>(retry, 1)};
  }
  window.push_back(now_seconds);
  return RateLimitDecision{true, 0};
}

void RateLimiter::sweep(std::int64_t now_seconds) {
  for (auto it = hits_.begin(); it != hits_.end();) {
    auto& window = it->second;
    while (!window.empty() &&
           window.front() <= now_seconds - window_seconds_) {
      window.pop_front();
    }
    if (window.empty()) {
      it = hits_.erase(it);
    } else {
      ++it;
    }
  }
}

}  // namespace chotolink
