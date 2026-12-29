#include "service.hpp"

#include <ctime>
#include <stdexcept>

#include "links.hpp"

namespace chotolink {

LinkService::~LinkService() { stop_flusher(); }

CreatedLink LinkService::create_link(const std::string& long_url) {
  const std::string created_at = iso_now_utc();
  const std::string delete_token = generate_delete_token();
  const std::string token_hash = sha256_hex(delete_token);

  // 6-character codes first; grow to 7 after repeated collisions
  // (REQUIREMENT.md section 6).
  for (int attempt = 0; attempt < 12; ++attempt) {
    const std::size_t length = attempt < 6 ? 6 : 7;
    const std::string code = generate_code(length);
    const auto id = store_.insert_link(code, long_url, created_at,
                                       std::nullopt, token_hash);
    if (!id.has_value()) {
      continue;  // Collision; try another code.
    }
    {
      std::unique_lock lock(cache_mutex_);
      cache_[code] = CacheEntry{*id, long_url, std::nullopt};
    }
    return CreatedLink{*id, code, long_url, created_at, delete_token};
  }
  throw std::runtime_error("could not generate a unique code");
}

std::optional<std::string> LinkService::resolve_and_count(
    const std::string& code) {
  {
    std::shared_lock lock(cache_mutex_);
    if (const auto it = cache_.find(code); it != cache_.end()) {
      const CacheEntry entry = it->second;
      count_click(entry.id);
      return entry.long_url;
    }
  }
  const auto stored = store_.find_by_code(code);
  if (!stored.has_value()) {
    return std::nullopt;
  }
  {
    std::unique_lock lock(cache_mutex_);
    cache_[code] =
        CacheEntry{stored->id, stored->long_url, stored->expires_at};
  }
  count_click(stored->id);
  return stored->long_url;
}

void LinkService::count_click(std::int64_t link_id) {
  const std::int64_t now = static_cast<std::int64_t>(std::time(nullptr));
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
    batch.last_clicked_at = iso_now_utc(
        last == last_clicks.end()
            ? static_cast<std::int64_t>(std::time(nullptr))
            : last->second);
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
