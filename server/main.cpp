#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include "App.h"

namespace {

constexpr int kPort = 3000;

struct Asset {
    std::string type;
    std::string body;
};

struct Player {};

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

}  // namespace

int main() {
    std::map<std::string, Asset, std::less<>> assets;
    if (!loadAssets(assets)) return 1;

    // Game rules live on the server and are sent to the browser.
    const std::string hello =
        nlohmann::json{{"type", "hello"}, {"goods", {"wood", "bread", "iron"}}}.dump();

    bool listening = false;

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
        .ws<Player>("/ws",
                    {
                        .maxPayloadLength = 4 * 1024,
                        .open = [&hello](auto *ws) { ws->send(hello, uWS::OpCode::TEXT); },
                    })
        // Loopback only: a reverse proxy handles HTTPS and public traffic.
        .listen("127.0.0.1", kPort,
                [&listening](auto *token) {
                    listening = token != nullptr;
                    if (listening) std::printf("listening on http://localhost:%d\n", kPort);
                    else std::fprintf(stderr, "cannot listen on port %d\n", kPort);
                    std::fflush(stdout);
                })
        .run();

    return listening ? 0 : 1;
}
