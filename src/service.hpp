#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

#include "store.hpp"

namespace chotolink {

struct CreatedLink {
  std::int64_t id = 0;
  std::string code;
  std::string long_url;
  std::string created_at;
  std::string delete_token;  // Shown once; only its hash is stored.
};

// The core engine (REQUIREMENT.md section 8): link creation, the in-memory
// redirect cache, and batched click counting.
//
// Redirects are answered from the cache; SQLite is read only on a cache
// miss. Clicks accumulate in atomic counters and are flushed to SQLite
// every few seconds and once more on graceful shutdown, so a crash can
// lose a few seconds of click counts — links themselves are written to
// SQLite immediately at creation and are never lost that way. No IP
// addresses, user agents, or referrers are recorded; only counts.
class LinkService {
 public:
  explicit LinkService(Store& store) : store_(store) {}
  ~LinkService();

  LinkService(const LinkService&) = delete;
  LinkService& operator=(const LinkService&) = delete;

  // Creates a link with a generated code. The URL must already be validated
  // (see validate_url). Throws std::runtime_error if no unique code can be
  // found after repeated collisions.
  CreatedLink create_link(const std::string& long_url);

  // Resolves a code to its long URL and counts the click, or returns
  // std::nullopt for an unknown code.
  std::optional<std::string> resolve_and_count(const std::string& code);

  // Writes accumulated click counts to SQLite now.
  void flush_clicks();

  // Starts the background flusher (default: every 5 seconds).
  void start_flusher(
      std::chrono::milliseconds interval = std::chrono::seconds(5));
  // Stops the background flusher and performs a final flush.
  void stop_flusher();

 private:
  struct CacheEntry {
    std::int64_t id = 0;
    std::string long_url;
    std::optional<std::string> expires_at;  // Enforced from Phase 3.
  };

  void count_click(std::int64_t link_id);

  Store& store_;

  std::shared_mutex cache_mutex_;
  std::unordered_map<std::string, CacheEntry> cache_;

  // Pending clicks keyed by (link id, Asia/Dhaka day), plus the most recent
  // click time per link. The map structure is guarded by counters_mutex_;
  // the counts themselves are atomic so the redirect path never blocks on
  // the flusher.
  std::mutex counters_mutex_;
  std::map<std::pair<std::int64_t, std::string>,
           std::shared_ptr<std::atomic<std::int64_t>>>
      pending_clicks_;
  std::unordered_map<std::int64_t, std::int64_t> last_click_epoch_;

  std::thread flusher_;
  std::mutex flusher_mutex_;
  std::condition_variable flusher_cv_;
  bool flusher_stop_ = false;
};

}  // namespace chotolink
