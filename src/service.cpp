#include "service.hpp"

#include <algorithm>
#include <ctime>
#include <stdexcept>

#include "links.hpp"

namespace chotolink {
namespace {

std::int64_t now_epoch() {
  return static_cast<std::int64_t>(std::time(nullptr));
}

bool is_expired(const std::optional<std::string>& expires_at,
                std::int64_t now) {
  if (!expires_at.has_value()) {
    return false;
  }
  const auto expiry = parse_iso8601(*expires_at);
  return expiry.has_value() && *expiry <= now;
}

}  // namespace

LinkService::~LinkService() { stop_flusher(); }

CreateResult LinkService::create_link(
    const std::string& long_url, const std::optional<std::string>& alias,
    const std::optional<std::string>& expires_at) {
  const std::string created_at = iso_now_utc();
  const std::string delete_token = generate_delete_token();
  const std::string token_hash = sha256_hex(delete_token);

  if (alias.has_value()) {
    const auto id = store_.insert_link(*alias, long_url, created_at,
                                       expires_at, token_hash, true);
    if (!id.has_value()) {
      return CreateResult{std::nullopt, true};
    }
    cache_put(CacheEntry{*id, *alias, long_url, expires_at, true});
    return CreateResult{
        CreatedLink{*id, *alias, long_url, created_at, expires_at,
                    delete_token},
        false};
  }

  // 6-character codes first; grow to 7 after repeated collisions
  // (REQUIREMENT.md section 6). A generated code that collides with an
  // existing alias hits the same unique constraint and simply retries.
  for (int attempt = 0; attempt < 12; ++attempt) {
    const std::size_t length = attempt < 6 ? 6 : 7;
    const std::string code = generate_code(length);
    const auto id = store_.insert_link(code, long_url, created_at, expires_at,
                                       token_hash, false);
    if (!id.has_value()) {
      continue;  // Collision; try another code.
    }
    cache_put(CacheEntry{*id, code, long_url, expires_at, false});
    return CreateResult{
        CreatedLink{*id, code, long_url, created_at, expires_at, delete_token},
        false};
  }
  throw std::runtime_error("could not generate a unique code");
}

std::optional<StoredLink> LinkService::find_link(const std::string& code) {
  if (auto exact = store_.find_by_code(code)) {
    return exact;
  }
  const std::string lowered = to_lower_ascii(code);
  if (lowered != code) {
    if (auto alias = store_.find_by_code(lowered);
        alias.has_value() && alias->is_alias) {
      return alias;
    }
  }
  return std::nullopt;
}

void LinkService::cache_put(const CacheEntry& entry) {
  std::unique_lock lock(cache_mutex_);
  cache_[entry.code] = entry;
}

void LinkService::cache_evict_code(const std::string& code) {
  std::unique_lock lock(cache_mutex_);
  cache_.erase(code);
  cache_.erase(to_lower_ascii(code));
}

ResolveResult LinkService::resolve_and_count(const std::string& code) {
  std::shared_lock lifecycle_lock(lifecycle_mutex_);
  const std::int64_t now = now_epoch();
  {
    std::shared_lock lock(cache_mutex_);
    auto it = cache_.find(code);
    if (it == cache_.end()) {
      it = cache_.find(to_lower_ascii(code));
      if (it != cache_.end() && !it->second.is_alias) {
        it = cache_.end();  // Generated codes are case-sensitive.
      }
    }
    if (it != cache_.end()) {
      const CacheEntry entry = it->second;
      if (is_expired(entry.expires_at, now)) {
        lock.unlock();
        cache_evict_code(entry.code);
        return ResolveResult{ResolveStatus::kExpired, ""};
      }
      count_click(entry.id);
      return ResolveResult{ResolveStatus::kFound, entry.long_url};
    }
  }
  const auto stored = find_link(code);
  if (!stored.has_value()) {
    return ResolveResult{ResolveStatus::kNotFound, ""};
  }
  if (is_expired(stored->expires_at, now)) {
    return ResolveResult{ResolveStatus::kExpired, ""};
  }
  cache_put(CacheEntry{stored->id, stored->code, stored->long_url,
                       stored->expires_at, stored->is_alias});
  count_click(stored->id);
  return ResolveResult{ResolveStatus::kFound, stored->long_url};
}

std::optional<LinkStats> LinkService::stats(const std::string& code) {
  // Hold flush_mutex_ so a background flush cannot move counts from memory
  // to SQLite halfway through this snapshot: DB totals + pending counters
  // then add up to the true live total. The lifecycle lock keeps deletion
  // from removing the row between the lookup and the stats queries.
  std::lock_guard flush_lock(flush_mutex_);
  std::shared_lock lifecycle_lock(lifecycle_mutex_);
  const auto stored = find_link(code);
  if (!stored.has_value()) {
    return std::nullopt;
  }

  const std::int64_t now = now_epoch();
  // The 7 Dhaka days ending today, oldest first.
  std::vector<std::string> days;
  for (int back = 6; back >= 0; --back) {
    days.push_back(dhaka_day(now - static_cast<std::int64_t>(back) * 86400));
  }
  const auto stored_days = store_.click_days(stored->id, days.front());

  LinkStats stats;
  stats.code = stored->code;
  stats.long_url = stored->long_url;
  stats.total_clicks = stored->total_clicks;
  stats.created_at = stored->created_at;
  stats.expires_at = stored->expires_at;
  stats.last_clicked_at = stored->last_clicked_at;
  for (const std::string& day : days) {
    const auto it = stored_days.find(day);
    stats.clicks_last_7_days.push_back(
        DayClicks{day, it == stored_days.end() ? 0 : it->second});
  }

  // Add clicks still pending in memory so stats are live, not up to
  // 5 seconds stale.
  std::lock_guard counters_lock(counters_mutex_);
  for (const auto& [key, counter] : pending_clicks_) {
    if (key.first != stored->id) {
      continue;
    }
    const std::int64_t pending = counter->load(std::memory_order_relaxed);
    stats.total_clicks += pending;
    for (DayClicks& day : stats.clicks_last_7_days) {
      if (day.day == key.second) {
        day.clicks += pending;
      }
    }
  }
  if (const auto it = last_click_epoch_.find(stored->id);
      it != last_click_epoch_.end()) {
    const std::string pending_last = iso_now_utc(it->second);
    if (!stats.last_clicked_at.has_value() ||
        pending_last > *stats.last_clicked_at) {
      stats.last_clicked_at = pending_last;
    }
  }
  return stats;
}

DeleteStatus LinkService::delete_link(const std::string& code,
                                      const std::string& token) {
  // Match stats' lock order (flush, then lifecycle). Serialize deletion
  // with in-flight flushes so counters cannot be written for a deleted row.
  std::lock_guard flush_lock(flush_mutex_);
  std::unique_lock lifecycle_lock(lifecycle_mutex_);
  const auto stored = find_link(code);
  if (!stored.has_value()) {
    return DeleteStatus::kNotFound;
  }
  if (token.empty() ||
      !constant_time_equal(sha256_hex(token), stored->delete_token_hash)) {
    return DeleteStatus::kForbidden;
  }
  store_.delete_link(stored->id);
  {
    std::unique_lock lock(cache_mutex_);
    for (auto it = cache_.begin(); it != cache_.end();) {
      if (it->second.id == stored->id) {
        it = cache_.erase(it);
      } else {
        ++it;
      }
    }
  }
  {
    std::lock_guard lock(counters_mutex_);
    for (auto it = pending_clicks_.begin(); it != pending_clicks_.end();) {
      if (it->first.first == stored->id) {
        it = pending_clicks_.erase(it);
      } else {
        ++it;
      }
    }
    last_click_epoch_.erase(stored->id);
  }
  return DeleteStatus::kDeleted;
}

void LinkService::count_click(std::int64_t link_id) {
  const std::int64_t now = now_epoch();
  const auto key = std::make_pair(link_id, dhaka_day(now));
  std::shared_ptr<std::atomic<std::int64_t>> counter;
  {
    std::lock_guard lock(counters_mutex_);
    auto& slot = pending_clicks_[key];
    if (!slot) {
      slot = std::make_shared<std::atomic<std::int64_t>>(0);
    }
    counter = slot;
    auto& last = last_click_epoch_[link_id];
    if (now > last) {
      last = now;
    }
  }
  counter->fetch_add(1, std::memory_order_relaxed);
}

void LinkService::flush_clicks() {
  std::lock_guard flush_lock(flush_mutex_);
  std::map<std::pair<std::int64_t, std::string>,
           std::shared_ptr<std::atomic<std::int64_t>>>
      pending;
  std::unordered_map<std::int64_t, std::int64_t> last_clicks;
  {
    std::lock_guard lock(counters_mutex_);
    pending.swap(pending_clicks_);
    last_clicks.swap(last_click_epoch_);
  }
  std::vector<ClickBatch> batches;
  for (const auto& [key, counter] : pending) {
    const std::int64_t clicks = counter->load(std::memory_order_relaxed);
    if (clicks == 0) {
      continue;
    }
    ClickBatch batch;
    batch.link_id = key.first;
    batch.day = key.second;
    batch.clicks = clicks;
    const auto last = last_clicks.find(key.first);
    batch.last_clicked_at =
        iso_now_utc(last == last_clicks.end() ? now_epoch() : last->second);
    batches.push_back(std::move(batch));
  }
  store_.apply_clicks(batches);
}

void LinkService::start_flusher(std::chrono::milliseconds interval) {
  flusher_ = std::thread([this, interval] {
    std::unique_lock lock(flusher_mutex_);
    while (!flusher_stop_) {
      if (flusher_cv_.wait_for(lock, interval,
                               [this] { return flusher_stop_; })) {
        break;
      }
      lock.unlock();
      try {
        flush_clicks();
        // Periodic cleanup: rows expired more than 30 days ago go away
        // (REQUIREMENT.md section 8). Their stats stop being readable
        // then; until that point an expired link still answers stats.
        store_.delete_expired_before(iso_now_utc(now_epoch() - 30 * 86400));
      } catch (...) {
        // A failed flush must not kill the server; the next interval (or
        // shutdown) retries with whatever has accumulated since. Counts
        // already swapped out of the map are lost — the same bounded loss
        // a crash would cause, documented in the README.
      }
      lock.lock();
    }
  });
}

void LinkService::stop_flusher() {
  {
    std::lock_guard lock(flusher_mutex_);
    if (flusher_stop_) {
      return;
    }
    flusher_stop_ = true;
  }
  flusher_cv_.notify_all();
  if (flusher_.joinable()) {
    flusher_.join();
  }
  flush_clicks();
}

}  // namespace chotolink
