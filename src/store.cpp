#include "store.hpp"

#include <sqlite3.h>

#include <stdexcept>

namespace chotolink {
namespace {

// RAII wrapper so prepared statements are finalized on every path.
struct Statement {
  sqlite3_stmt* stmt = nullptr;
  explicit Statement(sqlite3_stmt* prepared) : stmt(prepared) {}
  ~Statement() { sqlite3_finalize(stmt); }
  Statement(const Statement&) = delete;
  Statement& operator=(const Statement&) = delete;
};

std::string column_text(sqlite3_stmt* stmt, int column) {
  const auto* text = sqlite3_column_text(stmt, column);
  return text == nullptr ? std::string()
                         : reinterpret_cast<const char*>(text);
}

}  // namespace

Store::Store(const std::string& path) {
  if (sqlite3_open(path.c_str(), &db_) != SQLITE_OK) {
    const std::string message =
        db_ == nullptr ? "out of memory" : sqlite3_errmsg(db_);
    sqlite3_close(db_);
    db_ = nullptr;
    throw std::runtime_error("cannot open database at " + path + ": " +
                             message);
  }
  sqlite3_busy_timeout(db_, 5000);
  exec("PRAGMA journal_mode = WAL;");
  exec("PRAGMA foreign_keys = ON;");
  migrate();
}

Store::~Store() { sqlite3_close(db_); }

void Store::exec(const char* sql) {
  char* error = nullptr;
  if (sqlite3_exec(db_, sql, nullptr, nullptr, &error) != SQLITE_OK) {
    const std::string message = error == nullptr ? "unknown error" : error;
    sqlite3_free(error);
    throw std::runtime_error(std::string("database error: ") + message);
  }
}

void Store::migrate() {
  Statement version_stmt(nullptr);
  sqlite3_stmt* raw = nullptr;
  if (sqlite3_prepare_v2(db_, "PRAGMA user_version;", -1, &raw, nullptr) !=
      SQLITE_OK) {
    throw std::runtime_error("cannot read database schema version");
  }
  version_stmt.stmt = raw;
  int version = 0;
  if (sqlite3_step(raw) == SQLITE_ROW) {
    version = sqlite3_column_int(raw, 0);
  }

  // Migration 1: the full v1 schema (REQUIREMENT.md section 7), including
  // the alias/expiry/token columns Phase 3 needs, so no later migration is
  // required for them.
  if (version < 1) {
    exec(
        "BEGIN;"
        "CREATE TABLE links ("
        "  id                INTEGER PRIMARY KEY,"
        "  code              TEXT NOT NULL UNIQUE,"
        "  long_url          TEXT NOT NULL,"
        "  created_at        TEXT NOT NULL,"
        "  expires_at        TEXT,"
        "  total_clicks      INTEGER NOT NULL DEFAULT 0,"
        "  last_clicked_at   TEXT,"
        "  delete_token_hash TEXT NOT NULL"
        ");"
        "CREATE TABLE click_days ("
        "  link_id INTEGER NOT NULL REFERENCES links(id) ON DELETE CASCADE,"
        "  day     TEXT NOT NULL,"
        "  clicks  INTEGER NOT NULL DEFAULT 0,"
        "  PRIMARY KEY (link_id, day)"
        ");"
        "PRAGMA user_version = 1;"
        "COMMIT;");
    version = 1;
  }

  // Migration 2: remember which codes are custom aliases. Aliases resolve
  // case-insensitively; generated base62 codes are case-sensitive, and the
  // two can look identical, so the distinction has to be stored.
  if (version < 2) {
    exec(
        "BEGIN;"
        "ALTER TABLE links ADD COLUMN is_alias INTEGER NOT NULL DEFAULT 0;"
        "PRAGMA user_version = 2;"
        "COMMIT;");
  }
}

std::optional<std::int64_t> Store::insert_link(
    const std::string& code, const std::string& long_url,
    const std::string& created_at,
    const std::optional<std::string>& expires_at,
    const std::string& delete_token_hash, bool is_alias) {
  std::lock_guard lock(mutex_);
  sqlite3_stmt* raw = nullptr;
  const char* sql =
      "INSERT INTO links (code, long_url, created_at, expires_at, "
      "delete_token_hash, is_alias) VALUES (?, ?, ?, ?, ?, ?);";
  if (sqlite3_prepare_v2(db_, sql, -1, &raw, nullptr) != SQLITE_OK) {
    throw std::runtime_error("cannot prepare link insert");
  }
  Statement stmt(raw);
  sqlite3_bind_text(raw, 1, code.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(raw, 2, long_url.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(raw, 3, created_at.c_str(), -1, SQLITE_TRANSIENT);
  if (expires_at.has_value()) {
    sqlite3_bind_text(raw, 4, expires_at->c_str(), -1, SQLITE_TRANSIENT);
  } else {
    sqlite3_bind_null(raw, 4);
  }
  sqlite3_bind_text(raw, 5, delete_token_hash.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_int(raw, 6, is_alias ? 1 : 0);

  const int result = sqlite3_step(raw);
  if (result == SQLITE_CONSTRAINT) {
    return std::nullopt;  // Code already taken.
  }
  if (result != SQLITE_DONE) {
    throw std::runtime_error(std::string("cannot insert link: ") +
                             sqlite3_errmsg(db_));
  }
  return sqlite3_last_insert_rowid(db_);
}

std::optional<StoredLink> Store::find_by_code(const std::string& code) {
  std::lock_guard lock(mutex_);
  sqlite3_stmt* raw = nullptr;
  const char* sql =
      "SELECT id, code, long_url, created_at, expires_at, total_clicks, "
      "last_clicked_at, delete_token_hash, is_alias FROM links "
      "WHERE code = ?;";
  if (sqlite3_prepare_v2(db_, sql, -1, &raw, nullptr) != SQLITE_OK) {
    throw std::runtime_error("cannot prepare link lookup");
  }
  Statement stmt(raw);
  sqlite3_bind_text(raw, 1, code.c_str(), -1, SQLITE_TRANSIENT);
  if (sqlite3_step(raw) != SQLITE_ROW) {
    return std::nullopt;
  }
  StoredLink link;
  link.id = sqlite3_column_int64(raw, 0);
  link.code = column_text(raw, 1);
  link.long_url = column_text(raw, 2);
  link.created_at = column_text(raw, 3);
  if (sqlite3_column_type(raw, 4) != SQLITE_NULL) {
    link.expires_at = column_text(raw, 4);
  }
  link.total_clicks = sqlite3_column_int64(raw, 5);
  if (sqlite3_column_type(raw, 6) != SQLITE_NULL) {
    link.last_clicked_at = column_text(raw, 6);
  }
  link.delete_token_hash = column_text(raw, 7);
  link.is_alias = sqlite3_column_int(raw, 8) != 0;
  return link;
}

std::map<std::string, std::int64_t> Store::click_days(
    std::int64_t link_id, const std::string& from_day) {
  std::lock_guard lock(mutex_);
  sqlite3_stmt* raw = nullptr;
  const char* sql =
      "SELECT day, clicks FROM click_days WHERE link_id = ? AND day >= ? "
      "ORDER BY day;";
  if (sqlite3_prepare_v2(db_, sql, -1, &raw, nullptr) != SQLITE_OK) {
    throw std::runtime_error("cannot prepare daily click lookup");
  }
  Statement stmt(raw);
  sqlite3_bind_int64(raw, 1, link_id);
  sqlite3_bind_text(raw, 2, from_day.c_str(), -1, SQLITE_TRANSIENT);
  std::map<std::string, std::int64_t> days;
  while (sqlite3_step(raw) == SQLITE_ROW) {
    days[column_text(raw, 0)] = sqlite3_column_int64(raw, 1);
  }
  return days;
}

bool Store::delete_link(std::int64_t link_id) {
  std::lock_guard lock(mutex_);
  sqlite3_stmt* raw = nullptr;
  if (sqlite3_prepare_v2(db_, "DELETE FROM links WHERE id = ?;", -1, &raw,
                         nullptr) != SQLITE_OK) {
    throw std::runtime_error("cannot prepare link delete");
  }
  Statement stmt(raw);
  sqlite3_bind_int64(raw, 1, link_id);
  if (sqlite3_step(raw) != SQLITE_DONE) {
    throw std::runtime_error(std::string("cannot delete link: ") +
                             sqlite3_errmsg(db_));
  }
  return sqlite3_changes(db_) > 0;
}

std::int64_t Store::delete_expired_before(const std::string& cutoff_iso) {
  std::lock_guard lock(mutex_);
  sqlite3_stmt* raw = nullptr;
  if (sqlite3_prepare_v2(
          db_,
          "DELETE FROM links WHERE expires_at IS NOT NULL AND "
          "expires_at < ?;",
          -1, &raw, nullptr) != SQLITE_OK) {
    throw std::runtime_error("cannot prepare expired-link cleanup");
  }
  Statement stmt(raw);
  sqlite3_bind_text(raw, 1, cutoff_iso.c_str(), -1, SQLITE_TRANSIENT);
  if (sqlite3_step(raw) != SQLITE_DONE) {
    throw std::runtime_error(std::string("cannot clean up expired links: ") +
                             sqlite3_errmsg(db_));
  }
  return sqlite3_changes(db_);
}

void Store::apply_clicks(const std::vector<ClickBatch>& batches) {
  if (batches.empty()) {
    return;
  }
  std::lock_guard lock(mutex_);
  exec("BEGIN;");
  try {
    sqlite3_stmt* raw_update = nullptr;
    sqlite3_stmt* raw_day = nullptr;
    if (sqlite3_prepare_v2(db_,
                           "UPDATE links SET total_clicks = total_clicks + ?, "
                           "last_clicked_at = MAX(COALESCE(last_clicked_at, "
                           "''), ?) WHERE id = ?;",
                           -1, &raw_update, nullptr) != SQLITE_OK ||
        sqlite3_prepare_v2(db_,
                           "INSERT INTO click_days (link_id, day, clicks) "
                           "VALUES (?, ?, ?) ON CONFLICT (link_id, day) DO "
                           "UPDATE SET clicks = clicks + excluded.clicks;",
                           -1, &raw_day, nullptr) != SQLITE_OK) {
      sqlite3_finalize(raw_update);
      sqlite3_finalize(raw_day);
      throw std::runtime_error("cannot prepare click flush");
    }
    Statement update(raw_update);
    Statement day(raw_day);
    for (const ClickBatch& batch : batches) {
      sqlite3_reset(raw_update);
      sqlite3_bind_int64(raw_update, 1, batch.clicks);
      sqlite3_bind_text(raw_update, 2, batch.last_clicked_at.c_str(), -1,
                        SQLITE_TRANSIENT);
      sqlite3_bind_int64(raw_update, 3, batch.link_id);
      if (sqlite3_step(raw_update) != SQLITE_DONE) {
        throw std::runtime_error("cannot update click totals");
      }
      sqlite3_reset(raw_day);
      sqlite3_bind_int64(raw_day, 1, batch.link_id);
      sqlite3_bind_text(raw_day, 2, batch.day.c_str(), -1, SQLITE_TRANSIENT);
      sqlite3_bind_int64(raw_day, 3, batch.clicks);
      if (sqlite3_step(raw_day) != SQLITE_DONE) {
        throw std::runtime_error("cannot update daily click counts");
      }
    }
    exec("COMMIT;");
  } catch (...) {
    exec("ROLLBACK;");
    throw;
  }
}

}  // namespace chotolink
