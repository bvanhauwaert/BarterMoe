#include <cstdio>
#include <cstdlib>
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
#include "db.hpp"
#include "game.hpp"

namespace {

using json = nlohmann::json;
using Response = uWS::HttpResponse<false>;

constexpr int kDefaultPort = 3000;
// Browsers keep a cookie for at most 400 days; each visit starts that over.
constexpr long kCookieSeconds = 400L * 24 * 60 * 60;
constexpr std::size_t kMaxBody = 1024;

struct Asset {
    std::string type;
    std::string body;
};

struct Player {
    std::int64_t userId = 0;
};

using Socket = uWS::WebSocket<false, true, Player>;

struct Server {
    Database db;
    bool secureCookies = false;
    // Open sockets per player. A player may have several tabs open.
    std::map<std::int64_t, std::set<Socket *>> online;

    explicit Server(const std::string &dbPath) : db(dbPath) {}
};

// Only the files listed here are served, so a request can never reach
// anything else on disk. They are read once, at startup.
bool loadAssets(std::map<std::string, Asset, std::less<>> &assets) {
    const struct {
        const char *url, *path, *type;
    } files[] = {
        {"/", "web/index.html", "text/html; charset=utf-8"},
        {"/main.js", "web/main.js", "text/javascript; charset=utf-8"},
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

// Land not taken up by factories. Negative for a player who has more factories
// than fit, from before factories took land.
std::int64_t freeLand(const User &user) {
    return user.land - static_cast<std::int64_t>(user.factories.size()) * kFactoryLand;
}

json describe(const User &user) {
    json factories = json::array();
    for (const std::string &kind : user.factories) {
        for (const FactoryType &type : kFactoryTypes) {
            if (kind == type.kind)
                factories.push_back({{"name", type.name}, {"produces", type.produces}});
        }
    }
    // Amounts go as strings: JavaScript numbers cannot hold big integers exactly.
    json inventory = json::array();
    for (const char *good : kGoods) {
        const auto it = user.inventory.find(good);
        inventory.push_back(
            {{"good", good}, {"amount", it == user.inventory.end() ? "0" : it->second}});
    }
    return {{"name", user.name},
            {"land", user.land},
            {"freeLand", freeLand(user)},
            {"canBuild", freeLand(user) >= kFactoryLand},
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

std::string stateMessage(const User &user) {
    return json{{"type", "state"}, {"user", describe(user)}}.dump();
}

// The first message on a socket also says what can be built.
std::string helloMessage(const User &user) {
    json types = json::array();
    for (const FactoryType &type : kFactoryTypes)
        types.push_back({{"kind", type.kind}, {"name", type.name}, {"produces", type.produces}});
    return json{{"type", "state"}, {"user", describe(user)}, {"factoryTypes", std::move(types)}}
        .dump();
}

// Runs on the server thread. Advances every player, away or not, then tells
// those who are connected.
void tick(Server &server) {
    try {
        server.db.update([](World &world) { simulate(world, kTickSeconds); });
        for (const auto &[userId, sockets] : server.online) {
            const auto user = server.db.findById(userId);
            if (!user) continue;
            const std::string message = stateMessage(*user);
            for (Socket *ws : sockets) ws->send(message, uWS::OpCode::TEXT);
        }
    } catch (const std::exception &error) {
        std::fprintf(stderr, "tick: %s\n", error.what());
    }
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

    // Show it at once, also in the player's other tabs.
    if (const auto it = server.online.find(user->id); it != server.online.end()) {
        for (Socket *ws : it->second) ws->send(stateMessage(*updated), uWS::OpCode::TEXT);
    }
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
        .post("/api/register",
              [&server](auto *res, auto *req) { postRoute(server, res, req, registerPlayer); })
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
                                {user->id}, req->getHeader("sec-websocket-key"),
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
                                ws->send(helloMessage(*user), uWS::OpCode::TEXT);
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
        run(server, assets, port ? std::atoi(port) : kDefaultPort, listening);
    } catch (const std::exception &error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return listening ? 0 : 1;
}
