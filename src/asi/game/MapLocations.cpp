#include "MapLocations.h"

#include <windows.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <mutex>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace snowmap {
namespace {
using Bytes = std::vector<std::uint8_t>;
using Locations = std::vector<MapLocation>;
using Snapshot = std::shared_ptr<const Locations>;

std::uint16_t U16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}

std::uint32_t U32(const std::uint8_t* p) {
    return U16(p) | (static_cast<std::uint32_t>(U16(p + 2)) << 16);
}

// The game's level PAKs store this scene member uncompressed. Skip texture payloads
// by their ZIP entry sizes, and reject ZIP variants without a size in the local header.
Bytes ReadScene(const std::filesystem::path& pak) {
    std::ifstream input(pak, std::ios::binary);
    std::array<std::uint8_t, 30> header;
    constexpr std::uint32_t maxSceneSize = 32 * 1024 * 1024;
    for (unsigned entries = 0; entries < 4096 &&
         input.read(reinterpret_cast<char*>(header.data()), header.size()); ++entries) {
        if (U32(header.data()) != 0x04034b50 || (U16(&header[6]) & 9)) break;
        const auto size = U32(&header[18]);
        const auto nameSize = U16(&header[26]);
        if (size == 0xffffffff || nameSize > 1024) break;
        std::string name(nameSize, '\0');
        if (!input.read(name.data(), nameSize) || !input.seekg(U16(&header[28]), std::ios::cur)) break;
        if (name == "[scene]/data_for_ssl.bin" || name == "[scene]\\data_for_ssl.bin") {
            if (U16(&header[8]) != 0 || size != U32(&header[22]) || size > maxSceneSize) break;
            Bytes data(size);
            if (size && input.read(reinterpret_cast<char*>(data.data()), size)) return data;
            break;
        }
        if (!input.seekg(size, std::ios::cur)) break;
    }
    return {};
}

bool IsWord(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

// Each short scene string is prefixed by a uint16 length including its final NUL.
bool BackwardWord(const Bytes& data, size_t end, std::string_view& word, size_t& header) {
    size_t start = end;
    while (start && end - start < 192 && IsWord(data[start - 1])) --start;
    if (start < 2 || start == end || data[end] != 0 || U16(&data[start - 2]) != end - start + 1) return false;
    word = std::string_view(reinterpret_cast<const char*>(data.data() + start), end - start);
    header = start - 2;
    return true;
}

bool ForwardWord(const Bytes& data, size_t& offset, std::string_view& word) {
    if (data.size() - offset < 2) return false;
    const auto length = U16(&data[offset]);
    offset += 2;
    if (length == 0 || length > 192 || length > data.size() - offset || data[offset + length - 1]) return false;
    for (size_t i = 0; i + 1 < length; ++i) if (!IsWord(data[offset + i])) return false;
    word = std::string_view(reinterpret_cast<const char*>(data.data() + offset), length - 1);
    offset += length;
    return true;
}

std::optional<LocationKind> Classify(std::string_view icon, std::string_view id) {
    // Match the game's explicit symbols. A contract has many different sponsor
    // icons; use only zone identifiers which explicitly say CONTRACT.
    if (icon == "garageImg") return LocationKind::Garage;
    if (icon == "serviceHubImg") return LocationKind::Service;
    if (icon == "fuelStationImg" || icon == "fuelStationAltImg" || icon == "fuelStationAlt2Img") return LocationKind::Fuel;
    if (icon == "watchTowerImg") return LocationKind::Watchtower;
    if (icon == "gatewayImg") return LocationKind::Gateway;
    if (icon == "trailerShopImg") return LocationKind::TrailerStore;
    if (icon == "upgradeCreateImg") return LocationKind::Upgrade;
    if (icon == "contestImg") return LocationKind::Contest;
    if (icon == "townStorage" || icon == "constructionWarehouseImg") return LocationKind::Warehouse;
    auto contract = id.find("_CONTRACT");
    if (contract != id.npos && (contract + 9 == id.size() || id[contract + 9] == '_')) return LocationKind::Contract;
    if (icon == "taskImg" || icon == "taskSubImg" || icon == "troubleVehicleImg" ||
        icon == "troubleAltVehicleImg") return LocationKind::Task;
    if (icon == "lumberjackImg" || icon == "sawmillImg" || icon == "loggingImg") return LocationKind::Timber;
    if (icon == "factoryImg" || icon == "farmImg" || icon == "resupplyImg" ||
        icon == "constructionCargoImg" || icon == "craftStorage") return LocationKind::CargoSites;
    return {};
}

std::string ZoneLabel(std::string_view id) {
    // Zone IDs are stable across game languages. Drop the region/map prefix for
    // display while keeping suffixes that distinguish separate delivery sites.
    if (id.size() > 9 && id[2] == '_' && id[5] == '_' && id[8] == '_') id.remove_prefix(9);
    std::string name(id);
    for (auto& c : name) if (c == '_') c = ' ';
    return name;
}

std::vector<MapLocation> ParseScene(const Bytes& data) {
    Locations locations;
    std::unordered_set<std::string_view> ids;
    // A placed marker has X, Z, its unit heading, a scalar, zone ID, icon at
    // size 30, large icon and localization key. Require the complete record.
    for (size_t pos = 22; pos + 3 <= data.size(); ++pos) {
        if (data[pos] != '3' || data[pos + 1] != '0' || data[pos + 2] != 0) continue;
        size_t iconHeader, idHeader;
        std::string_view icon, id, large, key;
        if (!BackwardWord(data, pos + 2, icon, iconHeader) || icon.size() <= 2 || iconHeader == 0 ||
            !BackwardWord(data, iconHeader - 1, id, idHeader) || idHeader < 20) continue;
        size_t next = pos + 3;
        if (!ForwardWord(data, next, large) || large.empty() || !ForwardWord(data, next, key)) continue;
        const auto kind = Classify(icon.substr(0, icon.size() - 2), id);
        if (!kind) continue;
        std::array<float, 4> pose;
        std::memcpy(pose.data(), data.data() + idHeader - 20, sizeof(pose));
        const auto [x, z, dirX, dirZ] = pose;
        const float unit = dirX * dirX + dirZ * dirZ;
        if (!(std::abs(x) < 8192 && std::abs(z) < 8192 && unit > 0.9f && unit < 1.1f)) continue;
        if (ids.insert(id).second) locations.push_back({x, z, *kind, ZoneLabel(id), std::string(icon)});
    }
    return locations;
}

bool IsLevel(const std::string& id) {
    if (id.size() <= 6 || id.size() > 96 || id.compare(0, 6, "level_") != 0) return false;
    for (unsigned char c : id) if (!IsWord(c)) return false;
    return id.find("main_menu") == std::string::npos;
}

std::filesystem::path LevelPak(const std::string& levelId) {
    std::wstring executable(32768, L'\0');
    DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (!length || length >= executable.size()) return {};
    executable.resize(length);
    const auto bin = std::filesystem::path(executable).parent_path();
    const auto paks = bin.parent_path().parent_path() / "preload" / "paks" / "client";
    // Some official levels use an archive suffix absent from the logical level ID.
    for (const char* suffix : {".pak", "_new.pak", "_crop.pak"}) {
        const auto path = paks / (levelId + suffix);
        std::error_code ec;
        if (std::filesystem::is_regular_file(path, ec)) return path;
    }
    return {};
}

std::mutex cacheMutex;
std::unordered_map<std::string, Snapshot> cache;
const Snapshot empty = std::make_shared<const Locations>();

struct LoadJob {
    std::string levelId;
    HMODULE module = nullptr;
};

void CALLBACK Load(PTP_CALLBACK_INSTANCE instance, void* context) {
    std::unique_ptr<LoadJob> job(static_cast<LoadJob*>(context));
    FreeLibraryWhenCallbackReturns(instance, job->module);
    try {
        const auto path = LevelPak(job->levelId);
        if (path.empty()) return;
        auto found = std::make_shared<const Locations>(MapLocations::ReadArchive(path));
        std::lock_guard<std::mutex> guard(cacheMutex);
        cache.at(job->levelId) = std::move(found);
    } catch (const std::exception&) {
        // Keep the empty snapshot for a missing, unreadable or unsupported level.
    }
}
} // namespace

std::vector<MapLocation> MapLocations::ReadArchive(const std::filesystem::path& pak) {
    return ParseScene(ReadScene(pak));
}

std::shared_ptr<const std::vector<MapLocation>> MapLocations::ForLevel(const std::string& levelId) {
    if (!IsLevel(levelId)) return empty;
    std::lock_guard<std::mutex> guard(cacheMutex);
    auto [slot, inserted] = cache.try_emplace(levelId, empty);
    if (!inserted) return slot->second;
    auto job = std::make_unique<LoadJob>();
    job->levelId = levelId;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&Load), &job->module)) {
        if (TrySubmitThreadpoolCallback(Load, job.get(), nullptr)) job.release();
        else FreeLibrary(job->module);
    }
    return empty;
}
} // namespace snowmap
