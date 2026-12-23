#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "game.hpp"

struct sqlite3;

struct User {
    std::int64_t id = 0;
    std::string name;
    std::int64_t land = 0;
    std::vector<Factory> factories;      // oldest first
    // Amount per good, as a decimal integer of any size. A good that is not
    // listed here is one the player has none of.
    std::map<std::string, std::string> inventory;
    int warehouses = 0;
    mpz_class offered{};  // goods in open offers, which take storage too
};

// An open offer: the seller has set "give" aside and asks "want" for it.
struct Offer {
    std::int64_t id = 0;
    std::int64_t userId = 0;
    std::string seller;
    std::string giveGood;
    mpz_class give;
    std::string wantGood;
    mpz_class want;
};

enum class Trade { Done, NotEnough, TooManyOffers, NoSuchOffer, OwnOffer };

enum class Upgrade { Done, NotEnough, NoSuchFactory };

// What posting an offer traded right away.
struct Matched {
    Fill total;                      // paid and received by the player posting
    std::set<std::int64_t> sellers;  // whose resting offers were used
};

// The land auction as it stands.
struct Auction {
    struct Entry {
        std::int64_t userId = 0;
        std::string name;
        std::int64_t hectares = 0;  // owned by the bidder, which is their group
        mpz_class amount;           // set aside until the round ends
    };
    std::vector<Entry> bids;
    Bids highest;  // per group, this round
    Bids before;   // per group, the last round in which it bid
    long ticksLeft = 0;
    mpz_class coffers;
};

enum class BidResult { Done, TooLow, NotEnough };
enum class Purchase { Done, NoLand, NotEnough };

// All access to the database. Use from one thread only.
// Methods throw std::runtime_error if SQLite fails.
class Database {
public:
    explicit Database(const std::string &path);
    ~Database();
    Database(const Database &) = delete;
    Database &operator=(const Database &) = delete;

    // Returns nothing if the name is taken (ignoring case).
    std::optional<User> createUser(std::string_view name, std::string_view tokenKey);
    // Looks a player up by what tokenKey() made of their token.
    std::optional<User> findByToken(std::string_view tokenKey);
    std::optional<User> findById(std::int64_t userId);
    void addFactory(std::int64_t userId, std::string_view kind);
    // Pays for the next level, and moves the factory up to it.
    Upgrade upgradeFactory(std::int64_t userId, std::int64_t factoryId);
    // Removes it, which frees its land. Nothing else is returned. False if the
    // player has no such factory.
    bool closeFactory(std::int64_t userId, std::int64_t factoryId);
    // Hires or dismisses a factory's worker. False if it is not theirs.
    bool setWorker(std::int64_t userId, std::int64_t factoryId, bool hired);

    // Barter. Each of these happens completely or not at all.

    // First trades with any matching offers. What is left is posted, its goods
    // taken out of the inventory until it is taken or cancelled.
    Trade postOffer(std::int64_t userId, std::string_view giveGood, const mpz_class &give,
                    std::string_view wantGood, const mpz_class &want, Matched *matched = nullptr);
    // Returns the goods. Only for the player's own offers.
    Trade cancelOffer(std::int64_t userId, std::int64_t offerId);
    // Takes as much of the offer as the player can pay for. "sellerId" and
    // "filled" are set if it happens.
    Trade acceptOffer(std::int64_t userId, std::int64_t offerId, std::int64_t &sellerId,
                      Fill *filled = nullptr);

    // Offers that give one good for another, best price first. Kept in memory
    // until any offer changes, so the reference holds only until then.
    const std::vector<Offer> &offersFor(std::string_view giveGood, std::string_view wantGood);
    std::vector<Offer> offersBy(std::int64_t userId);
    // Goes up whenever any offer changes.
    std::uint64_t marketVersion() const { return marketVersion_; }

    // The land auction and the state. A bid can be raised but not withdrawn.
    // "least" is set to the lowest bid that would have been accepted.
    BidResult placeBid(std::int64_t userId, const mpz_class &amount, mpz_class &least);
    Auction auction(long roundTicks);
    // The lowest bid this player's group would accept now.
    static mpz_class leastBid(const Auction &auction, std::int64_t hectares);
    // Once a tick: the state pays out, and a round that is over is settled.
    // Returns who won land.
    std::vector<std::int64_t> advanceAuction(long roundTicks);

    // Pays the state for a warehouse on a free hectare.
    Purchase buyWarehouse(std::int64_t userId);
    // Frees the hectare. Nothing is paid back. False if the player has none.
    bool closeWarehouse(std::int64_t userId);

    // Registered players, whether or not they are around.
    std::int64_t userCount();

    // Writes a consistent copy of the whole database to a new file.
    void copyTo(const std::string &path);

    // Lets "change" alter every player's holdings, and saves the inventories it
    // altered.
    // All of it is saved, or none of it.
    void update(const std::function<void(World &)> &change);

private:
    void exec(const char *sql);
    mpz_class amountOf(std::int64_t userId, std::string_view good);
    void setAmount(std::int64_t userId, std::string_view good, const mpz_class &amount);
    std::optional<Offer> findOffer(std::int64_t offerId);
    bool nameTaken(std::string_view name);

    mpz_class stateValue(const char *key);
    void setStateValue(const char *key, const mpz_class &value);
    Bids lastBids();
    void settle();
    // After a trade: loses what of "good" no longer fits.
    void discardOverflow(std::int64_t userId, std::string_view good);
    void offersChanged();

    sqlite3 *db_ = nullptr;
    std::map<std::pair<std::string, std::string>, std::vector<Offer>> offerCache_;
    std::uint64_t marketVersion_ = 1;
};
