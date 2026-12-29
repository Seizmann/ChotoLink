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
#include <vector>

#include "store.hpp"

namespace chotolink {

struct CreatedLink {
  std::int64_t id = 0;
  std::string code;
  std::string long_url;
  std::string created_at;
  std::optional<std::string> expires_at;  // ISO 8601 UTC, nullopt = never.
  std::string delete_token;  // Shown once; only its hash is stored.
};

// Outcome of a create request: either the link, or alias_taken when the
// requested custom alias already exists (HTTP 409).
struct CreateResult {
  std::optional<CreatedLink> link;
  bool alias_taken = false;
};

enum class ResolveStatus { kFound, kNotFound, kExpired };

struct ResolveResult {
  ResolveStatus status = ResolveStatus::kNotFound;
  std::string long_url;  // Only when status is kFound.
};

struct DayClicks {
  std::string day;  // Asia/Dhaka YYYY-MM-DD
  std::int64_t clicks = 0;
};

struct LinkStats {
  std::string code;
  std::string long_url;
  std::int64_t total_clicks = 0;
  std::string created_at;
  std::optional<std::string> expires_at;
  std::optional<std::string> last_clicked_at;
  // Exactly 7 entries, oldest first, zero-filled (REQUIREMENT.md section 5).
  std::vector<DayClicks> clicks_last_7_days;
};

enum class DeleteStatus { kDeleted, kNotFound, kForbidden };

// The core engine (REQUIREMENT.md section 8): link creation, the in-memory
// redirect cache, and batched click counting.
//
// Redirects are answered from the cache; SQLite is read only on a cache
// miss. Clicks accumulate in atomic counters and are flushed to SQLite
// every few seconds and once more on graceful shutdown, so a crash can
// lose a few seconds of click counts — links themselves are written to
// SQLite immediately at creation and are never lost that way. No IP
// addresses, user agents, or referrers are recorded; only counts.
//
// Code lookup: generated codes are case-sensitive base62, custom aliases
// are stored lowercase. Resolution tries an exact match first, then the
// lowercased code, so /Niuna finds the alias "niuna" while a generated
// code keeps its exact case.
class LinkService {
 public:
  explicit LinkService(Store& store) : store_(store) {}
  ~LinkService();

  LinkService(const LinkService&) = delete;
  LinkService& operator=(const LinkService&) = delete;

  // Creates a link. The URL must already be validated (see validate_url);
  // `alias`, when given, must already be validated and normalized to
  // lowercase (see validate_alias); `expires_at`, when given, is ISO 8601
  // UTC in the future. Without an alias a code is generated. Throws
  // std::runtime_error if no unique generated code can be found.
  CreateResult create_link(const std::string& long_url,
                           const std::optional<std::string>& alias,
                           const std::optional<std::string>& expires_at);

  // Resolves a code and counts the click. Expired links return kExpired
  // (and are evicted from the cache); unknown codes return kNotFound.
  ResolveResult resolve_and_count(const std::string& code);

  // Live stats for a code, including clicks still pending in memory, or
  // std::nullopt for an unknown code. Expired links keep readable stats.
  std::optional<LinkStats> stats(const std::string& code);

  // Deletes a link when `token` matches the delete token issued at
  // creation (compared by hash, in constant time). Removes the row, the
  // cache entry, and any pending click counters immediately.
  DeleteStatus delete_link(const std::string& code, const std::string& token);

  // Writes accumulated click counts to SQLite now.
  void flush_clicks();

  // Starts the background flusher (default: every 5 seconds). Each cycle
  // also deletes rows that expired more than 30 days ago.
  void start_flusher(
      std::chrono::milliseconds interval = std::chrono::seconds(5));
  // Stops the background flusher and performs a final flush.
  void stop_flusher();

 private:
  struct CacheEntry {
    std::int64_t id = 0;
    std::string code;  // Canonical stored code.
    std::string long_url;
    std::optional<std::string> expires_at;
    bool is_alias = false;
  };

  void count_click(std::int64_t link_id);
  void cache_put(const CacheEntry& entry);
  void cache_evict_code(const std::string& code);
  // Exact match first, then lowercased-alias match.
  std::optional<StoredLink> find_link(const std::string& code);

  Store& store_;

  // Serializes deletion with resolves/stats so no operation can observe or
  // recreate state for a link while it is being removed.
  std::shared_mutex lifecycle_mutex_;

  std::shared_mutex cache_mutex_;
  std::unordered_map<std::string, CacheEntry> cache_;

  // Pending clicks keyed by (link id, Asia/Dhaka day), plus the most recent
  // click time per link. The map structure is guarded by counters_mutex_;
  // the counts themselves are atomic so the redirect path never blocks on
  // the flusher. flush_mutex_ serializes a flush against a stats snapshot
  // so stats never observe counts that are between memory and SQLite.
  std::mutex counters_mutex_;
  std::map<std::pair<std::int64_t, std::string>,
           std::shared_ptr<std::atomic<std::int64_t>>>
      pending_clicks_;
  std::unordered_map<std::int64_t, std::int64_t> last_click_epoch_;
  std::mutex flush_mutex_;

  std::thread flusher_;
  std::mutex flusher_mutex_;
  std::condition_variable flusher_cv_;
  bool flusher_stop_ = false;
};

}  // namespace chotolink
