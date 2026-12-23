#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include "App.h"
#include "auth.hpp"
#include "backup.hpp"
#include "db.hpp"
#include "game.hpp"

namespace {

using json = nlohmann::json;
using Response = uWS::HttpResponse<false>;

constexpr int kDefaultPort = 3000;
// Browsers keep a cookie for at most 400 days; each visit starts that over.
constexpr long kCookieSeconds = 400L * 24 * 60 * 60;
// A backup is taken this often, unless set otherwise, and this many are kept.
constexpr long kBackupTicks = 5000;
constexpr std::size_t kBackupsKept = 24;
// Room for an offer with two amounts of kMaxDigits each.
constexpr std::size_t kMaxBody = 4096;

struct Asset {
    std::string type;
    std::string body;
};

// What the chat remembers, in memory only: it is gone after a restart.
constexpr std::size_t kChatLines = 10;
constexpr std::size_t kChatLength = 140;  // characters
constexpr std::chrono::seconds kChatCooldown{3};

struct ChatLine {
    std::string name, text;
};

// What a socket remembers. The name and land are copies, so that ticks need not
// look them up: neither changes. Selling land would have to update it here.
struct Player {
    std::int64_t userId = 0;
    std::string name;
    std::int64_t land = 0;
};

using Socket = uWS::WebSocket<false, true, Player>;

struct Server {
    Database db;
    bool secureCookies = false;
    std::filesystem::path backupDir;
    long backupTicks = kBackupTicks;  // 0 for no backups
    long ticksSinceBackup = 0;
    long auctionTicks = kAuctionTicks;  // length of a round
    // Open sockets per player. A player may have several tabs open.
    std::map<std::int64_t, std::set<Socket *>> online;
    // Registered players. Kept here, as every state message carries it.
    std::int64_t users = 0;
    long ticks = 0;  // since the server started
    std::deque<ChatLine> chat;
    // When each player last said something.
    std::map<std::int64_t, std::chrono::steady_clock::time_point> spoke;

    explicit Server(const std::string &dbPath) : db(dbPath), users(db.userCount()) {}
};

// Only the files listed here are served, so a request can never reach
// anything else on disk. They are read once, at startup.
bool loadAssets(std::map<std::string, Asset, std::less<>> &assets) {
    const struct {
        const char *url, *path, *type;
    } files[] = {
        {"/", "web/index.html", "text/html; charset=utf-8"},
        {"/main.js", "web/main.js", "text/javascript; charset=utf-8"},
        {"/market.js", "web/market.js", "text/javascript; charset=utf-8"},
        {"/auction.js", "web/auction.js", "text/javascript; charset=utf-8"},
        {"/theme.js", "web/theme.js", "text/javascript; charset=utf-8"},
        {"/chat.js", "web/chat.js", "text/javascript; charset=utf-8"},
        {"/style.css", "web/style.css", "text/css; charset=utf-8"},
    };

    for (const auto &file : files) {
        std::ifstream in(file.path, std::ios::binary);
        if (!in) {
            std::fprintf(stderr, "cannot read %s (start from the project root)\n", file.path);
            return false;
        }
        std::string body{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        assets[file.url] = {file.type, std::move(body)};
    }
    return true;
}

std::string_view cookieValue(std::string_view header, std::string_view name) {
    while (!header.empty()) {
        const auto end = header.find(';');
        std::string_view pair = header.substr(0, end);
        header = end == std::string_view::npos ? "" : header.substr(end + 1);
        while (pair.starts_with(' ')) pair.remove_prefix(1);
        if (pair.starts_with(name) && pair.substr(name.size()).starts_with('='))
            return pair.substr(name.size() + 1);
    }
    return {};
}

// HttpOnly keeps the token out of reach of page scripts.
std::string tokenCookie(const Server &server, std::string_view token) {
    return "token=" + std::string(token) + "; Path=/; HttpOnly; SameSite=Strict; Max-Age=" +
           std::to_string(kCookieSeconds) + (server.secureCookies ? "; Secure" : "");
}

// Land not taken up by factories and warehouses. Negative for a player who has more factories
// than fit, from before factories took land.
std::int64_t freeLand(const User &user) {
    const auto used = static_cast<std::int64_t>(user.factories.size()) + user.warehouses;
    return user.land - used * kFactoryLand;
}

json describe(const User &user) {
    json factories = json::array();
    for (const Factory &factory : user.factories) {
        const FactoryType *type = findFactoryType(factory.kind);
        if (!type) continue;

        const mpz_class cost = upgradeCost(*type, factory.level);
        json needed = json::array();
        bool canUpgrade = true;
        for (const std::string_view name : upgradeGoodsAt(*type, factory.level)) {
            const std::string good(name);
            needed.push_back({{"good", good}, {"amount", cost.get_str()}});
            const auto it = user.inventory.find(good);
            if (it == user.inventory.end() || mpz_class(it->second, 10) < cost) canUpgrade = false;
        }
        factories.push_back({{"id", factory.id},
                             {"name", type->name},
                             {"produces", type->produces},
                             {"level", factory.level},
                             {"rate", production(factory.level, 1).get_str()},
                             {"hardness", type->hardness},
                             {"cost", std::move(needed)},
                             {"canUpgrade", canUpgrade},
                             {"worker", factory.worker},
                             {"wage", wage(factory.level, 1).get_str()},
                             {"food", type->food ? type->food : "bread or meat"}});
        for (const auto &[good, amount] : type->consumes) {
            if (!good) break;
            const mpz_class used = production(factory.level, 1) * amount;
            factories.back()["uses"].push_back({{"good", good}, {"amount", used.get_str()}});
        }
    }
    // Amounts go as strings: JavaScript numbers cannot hold big integers exactly.
    json inventory = json::array();
    for (const char *good : kGoods) {
        const auto it = user.inventory.find(good);
        inventory.push_back(
            {{"good", good}, {"amount", it == user.inventory.end() ? "0" : it->second}});
    }
    mpz_class used = user.offered;
    for (const auto &[good, amount] : user.inventory) {
        if (takesStorage(good)) used += mpz_class(amount, 10);
    }
    const mpz_class price = warehousePrice(user.warehouses);
    const auto gold = user.inventory.find("gold");
    const bool canBuy = freeLand(user) >= kFactoryLand && gold != user.inventory.end() &&
                        mpz_class(gold->second, 10) >= price;

    return {{"name", user.name},
            {"land", user.land},
            {"freeLand", freeLand(user)},
            {"canBuild", freeLand(user) >= kFactoryLand},
            {"storage",
             {{"used", used.get_str()},
              {"capacity", storageCapacity(user.warehouses).get_str()}}},
            {"warehouses", user.warehouses},
            {"warehousePrice", price.get_str()},
            {"canBuyWarehouse", canBuy},
            {"factories", std::move(factories)},
            {"inventory", std::move(inventory)}};
}

void reply(Response *res, const char *status, const json &body, const std::string &setCookie = {}) {
    res->cork([&] {
        res->writeStatus(status)
            ->writeHeader("Content-Type", "application/json")
            ->writeHeader("Cache-Control", "no-store");
        if (!setCookie.empty()) res->writeHeader("Set-Cookie", setCookie);
        res->end(body.dump());
    });
}

void replyError(Response *res, const char *status, const char *message) {
    reply(res, status, {{"error", message}});
}

// Runs work, turning an exception into a 500 reply instead of ending the server.
template <typename Work>
void guarded(Response *res, Work &&work) {
    try {
        work();
    } catch (const std::exception &error) {
        std::fprintf(stderr, "%s\n", error.what());
        replyError(res, "500 Internal Server Error", "Something went wrong.");
    }
}

std::optional<User> findPlayer(Server &server, std::string_view token) {
    if (token.empty()) return std::nullopt;
    return server.db.findByToken(tokenKey(token));
}

// The auction, as one player sees it.
json describeAuction(const Auction &auction, const User &viewer) {
    const std::int64_t mine = viewer.land / kHectare;
    // Every group that bids now or did before, and the viewer's own.
    Bids groups = auction.before;
    for (const auto &[hectares, amount] : auction.highest) groups[hectares];
    groups[mine];

    json list = json::array();
    for (const auto &[hectares, unused] : groups) {
        json group = {{"hectares", hectares}};
        if (const auto it = auction.before.find(hectares); it != auction.before.end())
            group["last"] = it->second.get_str();
        for (const Auction::Entry &bid : auction.bids) {
            if (bid.hectares != hectares || bid.amount != auction.highest.at(hectares)) continue;
            group["bidder"] = bid.name;
            group["bid"] = bid.amount.get_str();
            group["winning"] =
                bid.amount >= bidFloor(auction.highest, auction.before, hectares);
        }
        list.push_back(std::move(group));
    }

    json view = {{"secondsLeft", auction.ticksLeft * kTickSeconds},
                 {"coffers", auction.coffers.get_str()},
                 {"hectares", mine},
                 {"least", Database::leastBid(auction, mine).get_str()},
                 {"groups", std::move(list)}};
    for (const Auction::Entry &bid : auction.bids) {
        if (bid.userId == viewer.id) view["yourBid"] = bid.amount.get_str();
    }
    return view;
}

std::string stateMessage(const Server &server, const User &user, const Auction &auction) {
    return json{{"type", "state"},
                {"user", describe(user)},
                {"market", server.db.marketVersion()},
                {"players", {{"active", server.online.size()}, {"total", server.users}}},
                {"auction", describeAuction(auction, user)}}
        .dump();
}

// The first message on a socket also says what can be built and traded.
std::string helloMessage(Server &server, const User &user) {
    json types = json::array();
    for (const FactoryType &type : kFactoryTypes) {
        types.push_back({{"kind", type.kind}, {"name", type.name}, {"produces", type.produces}});
        for (const auto &[good, amount] : type.consumes) {
            if (good) types.back()["consumes"].push_back(good);
        }
    }
    return json{{"type", "state"},
                {"user", describe(user)},
                {"factoryTypes", std::move(types)},
                {"goods", kGoods},
                {"market", server.db.marketVersion()},
                {"players", {{"active", server.online.size()}, {"total", server.users}}},
                {"auction", describeAuction(server.db.auction(server.auctionTicks), user)}}
        .dump();
}

// Sends a player's new state to all their tabs.
void push(Server &server, const User &user) {
    if (const auto it = server.online.find(user.id); it != server.online.end()) {
        for (Socket *ws : it->second) ws->send(stateMessage(server, user, server.db.auction(server.auctionTicks)),
                                          uWS::OpCode::TEXT);
    }
}

// The game pauses while the copy is made.
void backupWhenDue(Server &server) {
    if (server.backupTicks <= 0 || ++server.ticksSinceBackup < server.backupTicks) return;
    server.ticksSinceBackup = 0;
    try {
        takeBackup(server.db, server.backupDir, kBackupsKept);
    } catch (const std::exception &error) {
        std::fprintf(stderr, "backup: %s\n", error.what());
    }
}

// Runs on the server thread. Advances every player, away or not, then tells
// those who are connected.
void tick(Server &server) {
    ++server.ticks;
    try {
        // First, so that the update below includes what was paid out or given back.
        for (const std::int64_t winner : server.db.advanceAuction(server.auctionTicks)) {
            const auto it = server.online.find(winner);
            if (it == server.online.end()) continue;
            for (Socket *ws : it->second) ws->getUserData()->land += kHectare;
        }
        // The connected players' holdings, as the tick leaves them.
        World connected;
        server.db.update([&](World &world) {
            if (server.ticks % kProductionTicks == 0) simulate(world, kTickSeconds);
            for (const auto &[userId, sockets] : server.online) {
                if (const auto it = world.find(userId); it != world.end())
                    connected.insert(*it);
            }
        });
        const Auction auction = server.db.auction(server.auctionTicks);
        for (const auto &[userId, sockets] : server.online) {
            const Player &player = *(*sockets.begin())->getUserData();
            Holdings &holdings = connected[userId];  // empty if they own nothing

            User user{userId, player.name, player.land, std::move(holdings.factories), {}};
            for (const auto &[good, amount] : holdings.inventory)
                user.inventory[good] = amount.get_str();
            user.warehouses = holdings.warehouses;
            user.offered = holdings.offered;
            const std::string message = stateMessage(server, user, auction);
            for (Socket *ws : sockets) ws->send(message, uWS::OpCode::TEXT);
        }
    } catch (const std::exception &error) {
        std::fprintf(stderr, "tick: %s\n", error.what());
    }
    backupWhenDue(server);
}

// "token" is what the browser already has, if anything.
void registerPlayer(Server &server, Response *res, const std::string &token,
                    const std::string &body) {
    // A second tab must not replace an account, which could never be recovered.
    if (const auto user = findPlayer(server, token))
        return reply(res, "200 OK", {{"user", describe(*user)}});

    const json input = json::parse(body, nullptr, false);
    if (!input.is_object() || !input.contains("username") || !input["username"].is_string())
        return replyError(res, "400 Bad Request", "Send a username.");

    const auto name = input["username"].get<std::string>();
    if (!validUsername(name))
        return replyError(res, "400 Bad Request",
                          "A name is 3 to 20 letters, digits or underscores.");

    const std::string fresh = newToken();
    const auto user = server.db.createUser(name, tokenKey(fresh));
    if (!user) return replyError(res, "409 Conflict", "That name is taken.");
    ++server.users;
    reply(res, "200 OK", {{"user", describe(*user)}}, tokenCookie(server, fresh));
}

void buildFactory(Server &server, Response *res, const std::string &token,
                  const std::string &body) {
    const auto user = findPlayer(server, token);
    if (!user) return replyError(res, "401 Unauthorized", "Register first.");

    const json input = json::parse(body, nullptr, false);
    if (!input.is_object() || !input.contains("kind") || !input["kind"].is_string() ||
        !isFactoryKind(input["kind"].get<std::string>()))
        return replyError(res, "400 Bad Request", "Choose a factory to build.");

    // Nothing else runs between this check and the insert: one thread does both.
    if (freeLand(*user) < kFactoryLand)
        return replyError(res, "409 Conflict", "You need 1 ha of free land.");

    server.db.addFactory(user->id, input["kind"].get<std::string>());
    const auto updated = server.db.findById(user->id);

    push(server, *updated);  // at once, also to the player's other tabs
    reply(res, "200 OK", {{"user", describe(*updated)}});
}

json describe(const Offer &offer, std::int64_t viewerId) {
    return {{"id", offer.id},
            {"seller", offer.seller},
            {"mine", offer.userId == viewerId},
            {"giveGood", offer.giveGood},
            {"give", offer.give.get_str()},
            {"wantGood", offer.wantGood},
            {"want", offer.want.get_str()}};
}

// What someone who wants to sell one good for another should know:
//   accept   offers they could take, best price first
//   mine     their own open offers, of any goods
json market(Server &server, std::int64_t userId, std::string_view sell, std::string_view buy) {
    constexpr std::size_t kShown = 20;
    json accept = json::array(), mine = json::array();
    if (isGood(sell) && isGood(buy) && sell != buy) {
        for (const Offer &offer : server.db.offersFor(buy, sell)) {
            if (accept.size() == kShown) break;
            if (offer.userId != userId)
                accept.push_back(describe(offer, userId));
        }
    }
    for (const Offer &offer : server.db.offersBy(userId)) mine.push_back(describe(offer, userId));
    return {{"accept", std::move(accept)},
            {"mine", std::move(mine)}};
}

// The reply to a trade: the new state on success, otherwise why not.
void replyTrade(Server &server, Response *res, std::int64_t userId, Trade result,
                const Matched &matched = {}) {
    // Those whose offers were used see it at once.
    for (const std::int64_t sellerId : matched.sellers) {
        if (const auto seller = server.db.findById(sellerId)) push(server, *seller);
    }
    switch (result) {
        case Trade::NotEnough:
            return replyError(res, "409 Conflict", "You don't have that much.");
        case Trade::TooManyOffers:
            return replyError(res, "409 Conflict", "Cancel an offer before posting another.");
        case Trade::NoSuchOffer:
            return replyError(res, "404 Not Found", "That offer is gone.");
        case Trade::OwnOffer:
            return replyError(res, "409 Conflict", "That is your own offer.");
        case Trade::Done:
            break;
    }
    const auto user = server.db.findById(userId);
    push(server, *user);
    json body = {{"user", describe(*user)}};
    if (matched.total.paid > 0)
        body["traded"] = {{"paid", matched.total.paid.get_str()},
                          {"received", matched.total.received.get_str()}};
    return reply(res, "200 OK", body);
}

std::string stringField(const json &input, const char *name) {
    if (!input.is_object() || !input.contains(name) || !input[name].is_string()) return {};
    return input[name].get<std::string>();
}

void postOffer(Server &server, Response *res, const std::string &token, const std::string &body) {
    const auto user = findPlayer(server, token);
    if (!user) return replyError(res, "401 Unauthorized", "Register first.");

    const json input = json::parse(body, nullptr, false);
    const std::string giveGood = stringField(input, "giveGood");
    const std::string wantGood = stringField(input, "wantGood");
    const auto give = parseAmount(stringField(input, "give"));
    const auto want = parseAmount(stringField(input, "want"));
    if (!isGood(giveGood) || !isGood(wantGood) || giveGood == wantGood)
        return replyError(res, "400 Bad Request", "Choose two different goods.");
    if (!give || !want)
        return replyError(res, "400 Bad Request", "Amounts are whole numbers above zero.");

    Matched matched;
    const Trade result =
        server.db.postOffer(user->id, giveGood, *give, wantGood, *want, &matched);
    replyTrade(server, res, user->id, result, matched);
}

// The id in a request, or 0, which nothing has.
std::string chatMessage(const Server &server) {
    json lines = json::array();
    for (const ChatLine &line : server.chat)
        lines.push_back({{"name", line.name}, {"text", line.text}});
    return json{{"type", "chat"}, {"lines", std::move(lines)}}.dump();
}

// The text as one line without spaces around it. Empty if there is nothing to
// say. The JSON parser has already checked that it is UTF-8.
std::string tidyChat(std::string text) {
    for (char &c : text) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
    }
    const auto first = text.find_first_not_of(' ');
    if (first == std::string::npos) return "";
    return text.substr(first, text.find_last_not_of(' ') - first + 1);
}

void say(Server &server, Response *res, const std::string &token, const std::string &body) {
    const auto user = findPlayer(server, token);
    if (!user) return replyError(res, "401 Unauthorized", "Register first.");

    const json input = json::parse(body, nullptr, false);
    if (!input.is_object() || !input.contains("text") || !input["text"].is_string())
        return replyError(res, "400 Bad Request", "Say something.");
    const std::string text = tidyChat(input["text"].get<std::string>());
    if (text.empty()) return replyError(res, "400 Bad Request", "Say something.");
    // In UTF-8, every byte but a continuation byte starts a character.
    std::size_t length = 0;
    for (const char c : text) length += (c & 0xc0) != 0x80;
    if (length > kChatLength)
        return replyError(res, "400 Bad Request", "At most 140 characters.");

    const auto now = std::chrono::steady_clock::now();
    const auto [last, first] = server.spoke.try_emplace(user->id, now);
    if (!first) {
        if (now - last->second < kChatCooldown)
            return replyError(res, "429 Too Many Requests", "Wait a few seconds.");
        last->second = now;
    }

    server.chat.push_back({user->name, text});
    if (server.chat.size() > kChatLines) server.chat.pop_front();

    const std::string message = chatMessage(server);
    for (const auto &[userId, sockets] : server.online) {
        for (Socket *ws : sockets) ws->send(message, uWS::OpCode::TEXT);
    }
    reply(res, "200 OK", json::object());
}

std::int64_t requestedId(const std::string &body) {
    const json input = json::parse(body, nullptr, false);
    if (!input.is_object() || !input.contains("id") || !input["id"].is_number_integer()) return 0;
    return input["id"].get<std::int64_t>();
}

void setWorker(Server &server, Response *res, const std::string &token, const std::string &body) {
    const auto user = findPlayer(server, token);
    if (!user) return replyError(res, "401 Unauthorized", "Register first.");

    const json input = json::parse(body, nullptr, false);
    if (!input.is_object() || !input.contains("hired") || !input["hired"].is_boolean())
        return replyError(res, "400 Bad Request", "Say whether to hire.");
    if (!server.db.setWorker(user->id, requestedId(body), input["hired"].get<bool>()))
        return replyError(res, "404 Not Found", "You have no such factory.");

    const auto updated = server.db.findById(user->id);
    push(server, *updated);
    reply(res, "200 OK", {{"user", describe(*updated)}});
}

void cancelOffer(Server &server, Response *res, const std::string &token, const std::string &body) {
    const auto user = findPlayer(server, token);
    if (!user) return replyError(res, "401 Unauthorized", "Register first.");
    replyTrade(server, res, user->id, server.db.cancelOffer(user->id, requestedId(body)));
}

void acceptOffer(Server &server, Response *res, const std::string &token, const std::string &body) {
    const auto user = findPlayer(server, token);
    if (!user) return replyError(res, "401 Unauthorized", "Register first.");

    std::int64_t sellerId = 0;
    Matched matched;
    const Trade result =
        server.db.acceptOffer(user->id, requestedId(body), sellerId, &matched.total);
    if (result == Trade::Done) matched.sellers.insert(sellerId);
    replyTrade(server, res, user->id, result, matched);
}

void upgradeFactory(Server &server, Response *res, const std::string &token,
                    const std::string &body) {
    const auto user = findPlayer(server, token);
    if (!user) return replyError(res, "401 Unauthorized", "Register first.");

    switch (server.db.upgradeFactory(user->id, requestedId(body))) {
        case Upgrade::NotEnough:
            return replyError(res, "409 Conflict", "You don't have enough for that yet.");
        case Upgrade::NoSuchFactory:
            return replyError(res, "404 Not Found", "You have no such factory.");
        case Upgrade::Done:
            break;
    }
    const auto updated = server.db.findById(user->id);
    push(server, *updated);
    reply(res, "200 OK", {{"user", describe(*updated)}});
}

void closeFactory(Server &server, Response *res, const std::string &token,
                  const std::string &body) {
    const auto user = findPlayer(server, token);
    if (!user) return replyError(res, "401 Unauthorized", "Register first.");
    if (!server.db.closeFactory(user->id, requestedId(body)))
        return replyError(res, "404 Not Found", "You have no such factory.");

    const auto updated = server.db.findById(user->id);
    push(server, *updated);
    reply(res, "200 OK", {{"user", describe(*updated)}});
}

void placeBid(Server &server, Response *res, const std::string &token, const std::string &body) {
    const auto user = findPlayer(server, token);
    if (!user) return replyError(res, "401 Unauthorized", "Register first.");

    const json input = json::parse(body, nullptr, false);
    const auto amount = parseAmount(stringField(input, "amount"));
    if (!amount) return replyError(res, "400 Bad Request", "Bid a whole number above zero.");

    mpz_class least;
    switch (server.db.placeBid(user->id, *amount, least)) {
        case BidResult::TooLow:
            return reply(res, "409 Conflict",
                         {{"error", "Bid at least " + least.get_str() + " gold."}});
        case BidResult::NotEnough:
            return replyError(res, "409 Conflict", "You don't have that much gold.");
        case BidResult::Done:
            break;
    }
    const auto updated = server.db.findById(user->id);
    push(server, *updated);
    reply(res, "200 OK",
          {{"user", describe(*updated)},
           {"auction", describeAuction(server.db.auction(server.auctionTicks), *updated)}});
}

void buyWarehouse(Server &server, Response *res, const std::string &token, const std::string &) {
    const auto user = findPlayer(server, token);
    if (!user) return replyError(res, "401 Unauthorized", "Register first.");

    switch (server.db.buyWarehouse(user->id)) {
        case Purchase::NoLand:
            return replyError(res, "409 Conflict", "You need 1 ha of free land.");
        case Purchase::NotEnough:
            return replyError(res, "409 Conflict", "You don't have enough gold.");
        case Purchase::Done:
            break;
    }
    const auto updated = server.db.findById(user->id);
    push(server, *updated);
    reply(res, "200 OK", {{"user", describe(*updated)}});
}

void closeWarehouse(Server &server, Response *res, const std::string &token, const std::string &) {
    const auto user = findPlayer(server, token);
    if (!user) return replyError(res, "401 Unauthorized", "Register first.");
    if (!server.db.closeWarehouse(user->id))
        return replyError(res, "404 Not Found", "You have no warehouse.");

    const auto updated = server.db.findById(user->id);
    push(server, *updated);
    reply(res, "200 OK", {{"user", describe(*updated)}});
}

// Handles a POST with a small JSON body, calling "handle" once it has arrived.
using PostHandler = void (*)(Server &, Response *, const std::string &token,
                             const std::string &body);

void postRoute(Server &server, Response *res, uWS::HttpRequest *req, PostHandler handle) {
    // Requiring JSON stops other sites from posting here with a plain form.
    if (!req->getHeader("content-type").starts_with("application/json"))
        return replyError(res, "415 Unsupported Media Type", "Send JSON.");

    // The request is gone once this returns, so copy what is needed later.
    std::string token(cookieValue(req->getHeader("cookie"), "token"));

    // If the browser disconnects, uWebSockets drops the handlers below.
    res->onAborted([] {});
    res->onData([&server, res, handle, token = std::move(token), body = std::string(),
                 rejected = false](std::string_view chunk, bool last) mutable {
        if (rejected) return;
        if (body.size() + chunk.size() > kMaxBody) {
            rejected = true;
            return replyError(res, "413 Payload Too Large", "Request too large.");
        }
        body.append(chunk);
        if (last) guarded(res, [&] { handle(server, res, token, body); });
    });
}

void run(Server &server, const std::map<std::string, Asset, std::less<>> &assets, int port,
         bool &listening) {
    uWS::Loop *loop = uWS::Loop::get();
    std::jthread gameLoop;

    uWS::App()
        .get("/*",
             [&assets](auto *res, auto *req) {
                 const auto it = assets.find(req->getUrl());
                 if (it == assets.end()) {
                     res->writeStatus("404 Not Found")->end("Not found");
                     return;
                 }
                 res->writeHeader("Content-Type", it->second.type)->end(it->second.body);
             })
        .get("/api/me",
             [&server](auto *res, auto *req) {
                 guarded(res, [&] {
                     const auto token = cookieValue(req->getHeader("cookie"), "token");
                     const auto user = findPlayer(server, token);
                     if (!user) return reply(res, "200 OK", {{"user", nullptr}});
                     reply(res, "200 OK", {{"user", describe(*user)}}, tokenCookie(server, token));
                 });
             })
        .get("/api/market",
             [&server](auto *res, auto *req) {
                 guarded(res, [&] {
                     const auto user =
                         findPlayer(server, cookieValue(req->getHeader("cookie"), "token"));
                     if (!user) return replyError(res, "401 Unauthorized", "Register first.");
                     reply(res, "200 OK",
                           market(server, user->id, req->getQuery("sell"), req->getQuery("buy")));
                 });
             })
        .post("/api/offers",
              [&server](auto *res, auto *req) { postRoute(server, res, req, postOffer); })
        .post("/api/offers/accept",
              [&server](auto *res, auto *req) { postRoute(server, res, req, acceptOffer); })
        .post("/api/offers/cancel",
              [&server](auto *res, auto *req) { postRoute(server, res, req, cancelOffer); })
        .post("/api/register",
              [&server](auto *res, auto *req) { postRoute(server, res, req, registerPlayer); })
        .post("/api/factories/upgrade",
              [&server](auto *res, auto *req) { postRoute(server, res, req, upgradeFactory); })
        .post("/api/chat",
              [&server](auto *res, auto *req) { postRoute(server, res, req, say); })
        .post("/api/factories/worker",
              [&server](auto *res, auto *req) { postRoute(server, res, req, setWorker); })
        .post("/api/factories/close",
              [&server](auto *res, auto *req) { postRoute(server, res, req, closeFactory); })
        .post("/api/bids",
              [&server](auto *res, auto *req) { postRoute(server, res, req, placeBid); })
        .post("/api/warehouses",
              [&server](auto *res, auto *req) { postRoute(server, res, req, buyWarehouse); })
        .post("/api/warehouses/close",
              [&server](auto *res, auto *req) { postRoute(server, res, req, closeWarehouse); })
        .post("/api/factories",
              [&server](auto *res, auto *req) { postRoute(server, res, req, buildFactory); })
        .ws<Player>(
            "/ws",
            {
                .maxPayloadLength = 4 * 1024,
                .upgrade =
                    [&server](auto *res, auto *req, auto *context) {
                        guarded(res, [&] {
                            const auto user =
                                findPlayer(server, cookieValue(req->getHeader("cookie"), "token"));
                            if (!user)
                                return replyError(res, "401 Unauthorized", "Register first.");
                            res->template upgrade<Player>(
                                {user->id, user->name, user->land},
                                req->getHeader("sec-websocket-key"),
                                req->getHeader("sec-websocket-protocol"),
                                req->getHeader("sec-websocket-extensions"), context);
                        });
                    },
                .open =
                    [&server](auto *ws) {
                        const std::int64_t userId = ws->getUserData()->userId;
                        server.online[userId].insert(ws);
                        try {
                            if (const auto user = server.db.findById(userId))
                                ws->send(helloMessage(server, *user), uWS::OpCode::TEXT);
                            ws->send(chatMessage(server), uWS::OpCode::TEXT);
                        } catch (const std::exception &error) {
                            // The next tick tries again.
                            std::fprintf(stderr, "%s\n", error.what());
                        }
                    },
                .close =
                    [&server](auto *ws, int, std::string_view) {
                        const auto it = server.online.find(ws->getUserData()->userId);
                        if (it == server.online.end()) return;
                        it->second.erase(ws);
                        if (it->second.empty()) server.online.erase(it);
                    },
            })
        // Loopback only: a reverse proxy handles HTTPS and public traffic.
        .listen("127.0.0.1", port,
                [&, port](auto *token) {
                    listening = token != nullptr;
                    if (listening) {
                        std::printf("listening on http://localhost:%d\n", port);
                        // The loop only keeps time: the work is handed to this thread,
                        // the only one that touches the database and the sockets.
                        gameLoop = startGameLoop([&server, loop] {
                            loop->defer([&server] { tick(server); });
                        });
                    } else {
                        std::fprintf(stderr, "cannot listen on port %d\n", port);
                    }
                    std::fflush(stdout);
                })
        .run();
}

}  // namespace

// Settings come from the environment:
//   BARTERMOE_DB              database file (default data/bartermoe.db)
//   BARTERMOE_PORT            default 3000
//   BARTERMOE_SECURE_COOKIE   set to 1 when served over HTTPS
//   BARTERMOE_BACKUP_DIR      default "backups" next to the database
//   BARTERMOE_BACKUP_TICKS    ticks between backups (default 5000), 0 for none
//   BARTERMOE_AUCTION_TICKS   length of a land auction round (default 4000)
int main() {
    std::map<std::string, Asset, std::less<>> assets;
    if (!loadAssets(assets)) return 1;
    if (!initAuth()) {
        std::fprintf(stderr, "cannot start libsodium\n");
        return 1;
    }

    const char *dbPath = std::getenv("BARTERMOE_DB");
    const char *port = std::getenv("BARTERMOE_PORT");
    const char *secure = std::getenv("BARTERMOE_SECURE_COOKIE");

    bool listening = false;
    try {
        const std::filesystem::path path = dbPath ? dbPath : "data/bartermoe.db";
        if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());

        Server server(path.string());
        server.secureCookies = secure && std::string_view(secure) == "1";
        const char *backupDir = std::getenv("BARTERMOE_BACKUP_DIR");
        const char *backupTicks = std::getenv("BARTERMOE_BACKUP_TICKS");
        server.backupDir = backupDir ? std::filesystem::path(backupDir) : path.parent_path() / "backups";
        if (backupTicks) server.backupTicks = std::atol(backupTicks);
        if (const char *ticks = std::getenv("BARTERMOE_AUCTION_TICKS"); ticks && std::atol(ticks) > 0)
            server.auctionTicks = std::atol(ticks);
        run(server, assets, port ? std::atoi(port) : kDefaultPort, listening);
    } catch (const std::exception &error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return listening ? 0 : 1;
}
