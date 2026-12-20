#include "backup.hpp"

#include <algorithm>
#include <ctime>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kPrefix = "bartermoe-";

}  // namespace

void takeBackup(Database &db, const fs::path &dir, std::size_t keep) {
    fs::create_directories(dir);

    // In UTC, and written so that the names sort by age.
    const std::time_t now = std::time(nullptr);
    std::tm parts{};
    gmtime_r(&now, &parts);
    char stamp[32];
    std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &parts);
    const fs::path file = dir / (std::string(kPrefix) + stamp + ".db");

    // Under another name until complete, so a half-written copy is never
    // mistaken for a backup.
    const fs::path partial = dir / "backup.tmp";
    fs::remove(partial);
    db.copyTo(partial.string());
    fs::rename(partial, file);

    std::vector<fs::path> copies;
    for (const auto &entry : fs::directory_iterator(dir)) {
        const std::string name = entry.path().filename().string();
        if (name.starts_with(kPrefix) && name.ends_with(".db")) copies.push_back(entry.path());
    }
    std::sort(copies.begin(), copies.end());
    for (std::size_t i = 0; i + keep < copies.size(); ++i) fs::remove(copies[i]);
}
