#include "auth.hpp"

#include <sodium.h>

#include <algorithm>

namespace {

std::string toHex(const unsigned char *data, std::size_t size) {
    std::string hex(size * 2 + 1, '\0');
    sodium_bin2hex(hex.data(), hex.size(), data, size);
    hex.pop_back();  // the terminating NUL
    return hex;
}

}  // namespace

bool initAuth() { return sodium_init() >= 0; }

bool validUsername(std::string_view name) {
    return name.size() >= 3 && name.size() <= 20 &&
           std::all_of(name.begin(), name.end(), [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                      c == '_';
           });
}

std::string newToken() {
    unsigned char bytes[32];
    randombytes_buf(bytes, sizeof bytes);
    return toHex(bytes, sizeof bytes);
}

std::string tokenKey(std::string_view token) {
    unsigned char digest[crypto_generichash_BYTES];
    crypto_generichash(digest, sizeof digest,
                       reinterpret_cast<const unsigned char *>(token.data()), token.size(), nullptr,
                       0);
    return toHex(digest, sizeof digest);
}
