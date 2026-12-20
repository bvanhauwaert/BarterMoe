#pragma once

// Copies of the database, taken while the game runs.

#include <filesystem>

#include "db.hpp"

// Writes a timestamped copy into "dir" and then removes all but the newest
// "keep" copies. Other files there are left alone. Throws std::runtime_error
// if the copy cannot be made, in which case nothing is removed.
void takeBackup(Database &db, const std::filesystem::path &dir, std::size_t keep);
