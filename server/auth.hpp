#pragma once

#include <string>
#include <string_view>

// Call once, before anything else here. False if libsodium cannot start.
bool initAuth();

bool validUsername(std::string_view name);

// A new random token. Holding it is what proves who a player is.
std::string newToken();
// What the database stores for a token, so a leaked database holds no usable cookies.
std::string tokenKey(std::string_view token);
