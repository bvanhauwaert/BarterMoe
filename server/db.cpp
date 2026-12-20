#include "db.hpp"

#include <sqlite3.h>

#include <stdexcept>

namespace {

[[noreturn]] void fail(sqlite3 *db) {
    throw std::runtime_error(std::string("database: ") + sqlite3_errmsg(db));
}

// A prepared statement. Values are always bound, never pasted into the SQL.
class Statement {
public:
    Statement(sqlite3 *db, const char *sql) : db_(db) {
        if (sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr) != SQLITE_OK) fail(db);
    }
    ~Statement() { sqlite3_finalize(stmt_); }
    Statement(const Statement &) = delete;
    Statement &operator=(const Statement &) = delete;

    Statement &bind(std::string_view text) {
        if (sqlite3_bind_text(stmt_, ++index_, text.data(), static_cast<int>(text.size()),
                              SQLITE_TRANSIENT) != SQLITE_OK)
            fail(db_);
        return *this;
    }
    Statement &bind(std::int64_t number) {
        if (sqlite3_bind_int64(stmt_, ++index_, number) != SQLITE_OK) fail(db_);
        return *this;
    }

    // True if there is a row to read.
    bool step() {
        const int result = sqlite3_step(stmt_);
        if (result == SQLITE_ROW) return true;
        if (result == SQLITE_DONE) return false;
        fail(db_);
    }

    std::int64_t number(int column) { return sqlite3_column_int64(stmt_, column); }
    std::string text(int column) {
        const auto *value = sqlite3_column_text(stmt_, column);
        return value ? reinterpret_cast<const char *>(value) : "";
    }

private:
    sqlite3 *db_;
    sqlite3_stmt *stmt_ = nullptr;
    int index_ = 0;
};

}  // namespace

Database::Database(const std::string &path) {
    if (sqlite3_open(path.c_str(), &db_) != SQLITE_OK) {
        const std::string message = sqlite3_errmsg(db_);
        sqlite3_close(db_);
        throw std::runtime_error("cannot open " + path + ": " + message);
    }
    sqlite3_busy_timeout(db_, 2000);
    exec("PRAGMA journal_mode = WAL");
    exec(R"sql(
        CREATE TABLE IF NOT EXISTS users (
            id        INTEGER PRIMARY KEY,
            name      TEXT NOT NULL UNIQUE COLLATE NOCASE,
            token_key TEXT NOT NULL UNIQUE,
            good      TEXT NOT NULL,
            land      INTEGER NOT NULL
        );
    )sql");
}

Database::~Database() { sqlite3_close(db_); }

void Database::exec(const char *sql) {
    if (sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) != SQLITE_OK) fail(db_);
}

bool Database::nameTaken(std::string_view name) {
    Statement query(db_, "SELECT 1 FROM users WHERE name = ?");
    return query.bind(name).step();
}

std::optional<User> Database::createUser(std::string_view name, std::string_view tokenKey) {
    if (nameTaken(name)) return std::nullopt;

    std::string rarest;
    std::int64_t fewest = 0;
    for (const char *good : kGoods) {
        Statement count(db_, "SELECT COUNT(*) FROM users WHERE good = ?");
        count.bind(good).step();
        if (rarest.empty() || count.number(0) < fewest) {
            rarest = good;
            fewest = count.number(0);
        }
    }

    Statement insert(db_, "INSERT INTO users (name, token_key, good, land) VALUES (?, ?, ?, ?)");
    insert.bind(name).bind(tokenKey).bind(rarest).bind(kStartingLand).step();
    return findByToken(tokenKey);
}

std::optional<User> Database::findByToken(std::string_view tokenKey) {
    Statement query(db_, "SELECT id, name, good, land FROM users WHERE token_key = ?");
    if (!query.bind(tokenKey).step()) return std::nullopt;
    return User{query.number(0), query.text(1), query.text(2), query.number(3)};
}
