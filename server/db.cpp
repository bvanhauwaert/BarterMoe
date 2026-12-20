#include "db.hpp"

#include <sqlite3.h>

#include <algorithm>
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
            kind    TEXT NOT NULL,
            level   INTEGER NOT NULL DEFAULT 1
        );
        CREATE INDEX IF NOT EXISTS factories_by_user ON factories(user_id);
        -- AUTOINCREMENT: an id is never reused, so a stale "accept" cannot hit
        -- a different offer.
        CREATE TABLE IF NOT EXISTS offers (
            id          INTEGER PRIMARY KEY AUTOINCREMENT,
            user_id     INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
            give_good   TEXT NOT NULL,
            give_amount TEXT NOT NULL,
            want_good   TEXT NOT NULL,
            want_amount TEXT NOT NULL
        );
        CREATE INDEX IF NOT EXISTS offers_by_goods ON offers(give_good, want_good);
    )sql");

    // Older databases gave each player a single good. Factories replaced that.
    if (Statement(db_, "SELECT 1 FROM pragma_table_info('users') WHERE name = 'good'").step())
        exec("ALTER TABLE users DROP COLUMN good");
    // Factories from before upgrades are all at level 1.
    if (!Statement(db_, "SELECT 1 FROM pragma_table_info('factories') WHERE name = 'level'")
             .step()) {
        exec("ALTER TABLE factories ADD COLUMN level INTEGER NOT NULL DEFAULT 1");
    }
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

    Statement insert(db_, "INSERT INTO users (name, token_key, land) VALUES (?, ?, ?)");
    insert.bind(name).bind(tokenKey).bind(kStartingLand).step();
    return findById(sqlite3_last_insert_rowid(db_));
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

    Statement factories(
        db_, "SELECT id, kind, level FROM factories WHERE user_id = ? ORDER BY id");
    factories.bind(user.id);
    while (factories.step())
        user.factories.push_back(
            {factories.number(0), factories.text(1), static_cast<int>(factories.number(2))});
    return user;
}

void Database::addFactory(std::int64_t userId, std::string_view kind) {
    Statement insert(db_, "INSERT INTO factories (user_id, kind) VALUES (?, ?)");
    insert.bind(userId).bind(kind).step();
}

bool Database::closeFactory(std::int64_t userId, std::int64_t factoryId) {
    Statement remove(db_, "DELETE FROM factories WHERE id = ? AND user_id = ?");
    remove.bind(factoryId).bind(userId).step();
    return sqlite3_changes(db_) > 0;
}

void Database::update(const std::function<void(World &)> &change) {
    Transaction transaction(db_);

    World world;
    Statement factories(db_,
                        "SELECT user_id, id, kind, level FROM factories ORDER BY id");
    while (factories.step())
        world[factories.number(0)].factories.push_back(
            {factories.number(1), factories.text(2), static_cast<int>(factories.number(3))});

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

namespace {

constexpr const char *kSelectOffers =
    "SELECT o.id, o.user_id, u.name, o.give_good, o.give_amount, o.want_good, o.want_amount "
    "FROM offers o JOIN users u ON u.id = o.user_id ";

Offer readOffer(Statement &row) {
    return {row.number(0), row.number(1), row.text(2),
            row.text(3),   mpz_class(row.text(4), 10),
            row.text(5),   mpz_class(row.text(6), 10)};
}

}  // namespace

mpz_class Database::amountOf(std::int64_t userId, std::string_view good) {
    Statement query(db_, "SELECT amount FROM inventory WHERE user_id = ? AND good = ?");
    if (!query.bind(userId).bind(good).step()) return 0;
    return mpz_class(query.text(0), 10);
}

void Database::setAmount(std::int64_t userId, std::string_view good, const mpz_class &amount) {
    Statement save(db_,
                   "INSERT INTO inventory (user_id, good, amount) VALUES (?, ?, ?) "
                   "ON CONFLICT (user_id, good) DO UPDATE SET amount = excluded.amount");
    save.bind(userId).bind(good).bind(amount.get_str()).step();
}

std::optional<Offer> Database::findOffer(std::int64_t offerId) {
    const std::string sql = std::string(kSelectOffers) + "WHERE o.id = ?";
    Statement query(db_, sql.c_str());
    if (!query.bind(offerId).step()) return std::nullopt;
    return readOffer(query);
}

Trade Database::postOffer(std::int64_t userId, std::string_view giveGood, const mpz_class &give,
                          std::string_view wantGood, const mpz_class &want, Matched *matched) {
    Transaction transaction(db_);

    Statement open(db_, "SELECT COUNT(*) FROM offers WHERE user_id = ?");
    open.bind(userId).step();
    if (open.number(0) >= kMaxOpenOffers) return Trade::TooManyOffers;

    const mpz_class held = amountOf(userId, giveGood);
    if (held < give) return Trade::NotEnough;
    setAmount(userId, giveGood, held - give);

    Matched done;
    mpz_class left = give;
    // Best price first, so the first that does not match ends the search.
    for (const Offer &resting : offersFor(wantGood, giveGood)) {
        if (left == 0 || !pricesMatch(resting.give, resting.want, give, want)) break;
        if (resting.userId == userId) continue;
        const Fill fill = fillFrom(resting.give, resting.want, left);
        if (fill.paid == 0) continue;  // cannot be split that small

        setAmount(userId, wantGood, amountOf(userId, wantGood) + fill.received);
        setAmount(resting.userId, giveGood, amountOf(resting.userId, giveGood) + fill.paid);
        if (fill.received == resting.give) {
            Statement(db_, "DELETE FROM offers WHERE id = ?").bind(resting.id).step();
        } else {
            const mpz_class give_ = resting.give - fill.received;
            const mpz_class want_ = resting.want - fill.paid;
            Statement update(db_,
                             "UPDATE offers SET give_amount = ?, want_amount = ? WHERE id = ?");
            update.bind(give_.get_str()).bind(want_.get_str()).bind(resting.id).step();
        }
        left -= fill.paid;
        done.total.paid += fill.paid;
        done.total.received += fill.received;
        done.sellers.insert(resting.userId);
    }

    if (left > 0) {
        // The rest asks the same price, rounded in the poster's favour.
        mpz_class wanted = left * want;
        mpz_cdiv_q(wanted.get_mpz_t(), wanted.get_mpz_t(), give.get_mpz_t());
        Statement insert(
            db_,
            "INSERT INTO offers (user_id, give_good, give_amount, want_good, want_amount) "
            "VALUES (?, ?, ?, ?, ?)");
        insert.bind(userId).bind(giveGood).bind(left.get_str());
        insert.bind(wantGood).bind(wanted.get_str()).step();
    }

    transaction.commit();
    offersChanged();
    if (matched) *matched = std::move(done);
    return Trade::Done;
}

Trade Database::cancelOffer(std::int64_t userId, std::int64_t offerId) {
    Transaction transaction(db_);
    const auto offer = findOffer(offerId);
    // Someone else's offer is reported as missing.
    if (!offer || offer->userId != userId) return Trade::NoSuchOffer;

    setAmount(userId, offer->giveGood, amountOf(userId, offer->giveGood) + offer->give);
    Statement(db_, "DELETE FROM offers WHERE id = ?").bind(offerId).step();
    transaction.commit();
    offersChanged();
    return Trade::Done;
}

Trade Database::acceptOffer(std::int64_t userId, std::int64_t offerId, std::int64_t &sellerId) {
    Transaction transaction(db_);
    const auto offer = findOffer(offerId);
    if (!offer) return Trade::NoSuchOffer;
    if (offer->userId == userId) return Trade::OwnOffer;

    const mpz_class paying = amountOf(userId, offer->wantGood);
    if (paying < offer->want) return Trade::NotEnough;

    setAmount(userId, offer->wantGood, paying - offer->want);
    setAmount(userId, offer->giveGood, amountOf(userId, offer->giveGood) + offer->give);
    setAmount(offer->userId, offer->wantGood,
              amountOf(offer->userId, offer->wantGood) + offer->want);
    Statement(db_, "DELETE FROM offers WHERE id = ?").bind(offerId).step();

    transaction.commit();
    offersChanged();
    sellerId = offer->userId;
    return Trade::Done;
}

void Database::offersChanged() {
    offerCache_.clear();
    ++marketVersion_;
}

const std::vector<Offer> &Database::offersFor(std::string_view giveGood, std::string_view wantGood) {
    std::pair<std::string, std::string> goods{giveGood, wantGood};
    if (const auto it = offerCache_.find(goods); it != offerCache_.end()) return it->second;

    const std::string sql =
        std::string(kSelectOffers) + "WHERE o.give_good = ? AND o.want_good = ? ORDER BY o.id";
    Statement query(db_, sql.c_str());
    query.bind(giveGood).bind(wantGood);
    std::vector<Offer> offers;
    while (query.step()) offers.push_back(readOffer(query));

    // SQLite cannot compare big integers. Equal prices stay oldest first.
    std::stable_sort(offers.begin(), offers.end(), [](const Offer &a, const Offer &b) {
        return betterPrice(a.give, a.want, b.give, b.want);
    });
    return offerCache_.emplace(std::move(goods), std::move(offers)).first->second;
}

std::vector<Offer> Database::offersBy(std::int64_t userId) {
    const std::string sql = std::string(kSelectOffers) + "WHERE o.user_id = ? ORDER BY o.id";
    Statement query(db_, sql.c_str());
    query.bind(userId);
    std::vector<Offer> offers;
    while (query.step()) offers.push_back(readOffer(query));
    return offers;
}

Upgrade Database::upgradeFactory(std::int64_t userId, std::int64_t factoryId) {
    Transaction transaction(db_);

    Statement query(db_, "SELECT kind, level FROM factories WHERE id = ? AND user_id = ?");
    if (!query.bind(factoryId).bind(userId).step()) return Upgrade::NoSuchFactory;
    const FactoryType *type = findFactoryType(query.text(0));
    if (!type) return Upgrade::NoSuchFactory;
    const int level = static_cast<int>(query.number(1));

    const mpz_class cost = upgradeCost(*type, level);
    for (const char *good : type->upgradeGoods) {
        if (!good) break;
        const mpz_class held = amountOf(userId, good);
        if (held < cost) return Upgrade::NotEnough;  // undoes what was taken
        setAmount(userId, good, held - cost);
    }

    Statement raise(db_, "UPDATE factories SET level = level + 1 WHERE id = ?");
    raise.bind(factoryId).step();
    transaction.commit();
    return Upgrade::Done;
}

void Database::copyTo(const std::string &path) {
    sqlite3 *copy = nullptr;
    int result = sqlite3_open(path.c_str(), &copy);
    if (result == SQLITE_OK) {
        sqlite3_backup *backup = sqlite3_backup_init(copy, "main", db_, "main");
        if (backup) {
            sqlite3_backup_step(backup, -1);  // everything in one go
            result = sqlite3_backup_finish(backup);
        } else {
            result = sqlite3_errcode(copy);
        }
    }
    sqlite3_close(copy);
    if (result != SQLITE_OK)
        throw std::runtime_error("cannot copy the database: " +
                                 std::string(sqlite3_errstr(result)));
}
