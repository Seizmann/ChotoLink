#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

namespace chotolink {

struct StoredLink {
  std::int64_t id = 0;
  std::string code;
  std::string long_url;
  std::string created_at;
  std::optional<std::string> expires_at;
  std::int64_t total_clicks = 0;
  std::optional<std::string> last_clicked_at;
  std::string delete_token_hash;
  bool is_alias = false;
};

// One link's accumulated clicks, ready to be written in a batch flush.
struct ClickBatch {
  std::int64_t link_id = 0;
  std::string day;               // Asia/Dhaka YYYY-MM-DD
  std::int64_t clicks = 0;
  std::string last_clicked_at;   // ISO 8601 UTC
};

// SQLite persistence (REQUIREMENT.md section 7): one file, WAL mode, schema
// migrations tracked with PRAGMA user_version. All access is serialized with
// a mutex — writes are rare (link creation, 5-second click flushes) and
// redirects are served from the in-memory cache, so contention is a
// non-issue at this scale.
class Store {
 public:
  // Opens (creating if needed) the database at `path` and applies pending
  // migrations. Throws std::runtime_error on failure.
  explicit Store(const std::string& path);
  ~Store();

  Store(const Store&) = delete;
  Store& operator=(const Store&) = delete;

  // Inserts a link. Returns the new row id, or std::nullopt when the code
  // is already taken (the caller retries with a fresh generated code).
  std::optional<std::int64_t> insert_link(
      const std::string& code, const std::string& long_url,
      const std::string& created_at,
      const std::optional<std::string>& expires_at,
      const std::string& delete_token_hash, bool is_alias);

  std::optional<StoredLink> find_by_code(const std::string& code);

  // Daily click counts for one link from `from_day` (Asia/Dhaka YYYY-MM-DD)
  // onwards, keyed by day. Days without clicks are absent.
  std::map<std::string, std::int64_t> click_days(std::int64_t link_id,
                                                 const std::string& from_day);

  // Deletes a link (its click_days rows cascade). Returns false when no
  // such row exists.
  bool delete_link(std::int64_t link_id);

  // Deletes links that expired before `cutoff_iso` (the periodic cleanup
  // for long-expired rows, REQUIREMENT.md section 8). Returns rows removed.
  std::int64_t delete_expired_before(const std::string& cutoff_iso);

  // Applies accumulated click counts in one transaction.
  void apply_clicks(const std::vector<ClickBatch>& batches);

 private:
  void exec(const char* sql);
  void migrate();

  sqlite3* db_ = nullptr;
  std::mutex mutex_;
};

}  // namespace chotolink
