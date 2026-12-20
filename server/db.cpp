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

    // Makes the statement ready to bind and run again.
    Statement &reset() {
        sqlite3_reset(stmt_);
        index_ = 0;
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

// Everything between construction and commit() happens, or none of it does.
class Transaction {
public:
    explicit Transaction(sqlite3 *db) : db_(db) { run("BEGIN"); }
    ~Transaction() {
        if (!done_) sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    Transaction(const Transaction &) = delete;
    Transaction &operator=(const Transaction &) = delete;

    void commit() {
        run("COMMIT");
        done_ = true;
    }

private:
    void run(const char *sql) {
        if (sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) != SQLITE_OK) fail(db_);
    }

    sqlite3 *db_;
    bool done_ = false;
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
    // Safe with WAL, and avoids waiting for the disk on every tick.
    exec("PRAGMA synchronous = NORMAL");
    exec("PRAGMA foreign_keys = ON");
    exec(R"sql(
        CREATE TABLE IF NOT EXISTS users (
            id        INTEGER PRIMARY KEY,
            name      TEXT NOT NULL UNIQUE COLLATE NOCASE,
            token_key TEXT NOT NULL UNIQUE,
            land      INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS inventory (
            user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
            good    TEXT NOT NULL,
            amount  TEXT NOT NULL,
            PRIMARY KEY (user_id, good)
        ) WITHOUT ROWID;
        CREATE TABLE IF NOT EXISTS factories (
            id      INTEGER PRIMARY KEY,
            user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
            kind    TEXT NOT NULL
        );
        CREATE INDEX IF NOT EXISTS factories_by_user ON factories(user_id);
    )sql");

    // Older databases gave each player a single good. Factories replaced that.
    if (Statement(db_, "SELECT 1 FROM pragma_table_info('users') WHERE name = 'good'").step())
        exec("ALTER TABLE users DROP COLUMN good");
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

    // All or nothing, so that no player ends up without their factories.
    Transaction transaction(db_);
    Statement insert(db_, "INSERT INTO users (name, token_key, land) VALUES (?, ?, ?)");
    insert.bind(name).bind(tokenKey).bind(kStartingLand).step();

    const std::int64_t userId = sqlite3_last_insert_rowid(db_);
    for (const char *kind : kStartingFactories) {
        Statement factory(db_, "INSERT INTO factories (user_id, kind) VALUES (?, ?)");
        factory.bind(userId).bind(kind).step();
    }
    transaction.commit();
    return findById(userId);
}

std::optional<User> Database::findByToken(std::string_view tokenKey) {
    Statement query(db_, "SELECT id FROM users WHERE token_key = ?");
    if (!query.bind(tokenKey).step()) return std::nullopt;
    return findById(query.number(0));
}

std::optional<User> Database::findById(std::int64_t userId) {
    Statement query(db_, "SELECT id, name, land FROM users WHERE id = ?");
    if (!query.bind(userId).step()) return std::nullopt;
    User user{query.number(0), query.text(1), query.number(2), {}, {}};

    Statement inventory(db_, "SELECT good, amount FROM inventory WHERE user_id = ?");
    inventory.bind(user.id);
    while (inventory.step()) user.inventory[inventory.text(0)] = inventory.text(1);

    Statement factories(db_, "SELECT kind FROM factories WHERE user_id = ? ORDER BY id");
    factories.bind(user.id);
    while (factories.step()) user.factories.push_back(factories.text(0));
    return user;
}

void Database::update(const std::function<void(World &)> &change) {
    Transaction transaction(db_);

    World world;
    Statement factories(db_,
                        "SELECT user_id, kind, COUNT(*) FROM factories GROUP BY user_id, kind");
    while (factories.step())
        world[factories.number(0)].factories[factories.text(1)] = factories.number(2);

    Statement inventory(db_, "SELECT user_id, good, amount FROM inventory");
    while (inventory.step())
        world[inventory.number(0)].inventory[inventory.text(1)] = mpz_class(inventory.text(2), 10);

    const World before = world;
    change(world);

    Statement save(db_,
                   "INSERT INTO inventory (user_id, good, amount) VALUES (?, ?, ?) "
                   "ON CONFLICT (user_id, good) DO UPDATE SET amount = excluded.amount");
    for (const auto &[userId, player] : world) {
        const auto old = before.find(userId);
        for (const auto &[good, amount] : player.inventory) {
            if (old != before.end()) {
                const auto was = old->second.inventory.find(good);
                if (was != old->second.inventory.end() && was->second == amount) continue;
            }
            save.reset().bind(userId).bind(good).bind(amount.get_str()).step();
        }
    }

    transaction.commit();
}
