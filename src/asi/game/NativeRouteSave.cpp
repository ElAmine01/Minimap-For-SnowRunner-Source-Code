#include "NativeRouteSave.h"

#include <nlohmann/json.hpp>
#include <cmath>
#include <algorithm>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <iterator>

namespace snowmap::game {
namespace fs = std::filesystem;
namespace {
using Json = nlohmann::json;

std::string ReadSave(const fs::path& path, std::uintmax_t size) {
    std::ifstream input(path, std::ios::binary);
    if (!input || size > static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max()))
        throw std::runtime_error("Cannot read save");
    std::string text(static_cast<std::size_t>(size), '\0');
    if (!input.read(text.data(), static_cast<std::streamsize>(size)) || input.peek() != std::char_traits<char>::eof())
        throw std::runtime_error("Save is being replaced");
    while (!text.empty() && text.back() == '\0') text.pop_back();
    return text;
}

bool SamePoint(const Waypoint& a, const Waypoint& b) {
    return a.world[0] == b.world[0] && a.world[2] == b.world[2];
}

std::vector<Waypoint> ParseRoute(const std::string& text, const fs::path& path, const std::string& level) {
    const auto doc = Json::parse(text);
    const auto& save = doc.at(path.stem().string()).at("SslValue");
    if (save.value("lastLoadedLevel", std::string{}) != level) return {};
    auto routes = save.find("waypoints");
    if (routes == save.end() || !routes->is_object()) return {};
    auto route = routes->find(level);
    if (route == routes->end() || !route->is_array()) return {};

    // A type-0 origin followed by type-1 targets is the saved GPS path. Its origin
    // can remain at the truck's original position after the truck has driven away.
    // Other layouts (including two type-0 entries) also exist; preserve those.
    const auto hasType = [](const Json& entry, int expected) {
        const auto type = entry.find("type");
        return type != entry.end() && type->is_number_integer() && *type == expected;
    };
    auto firstTarget = route->begin();
    if (route->size() >= 2 && hasType(*firstTarget, 0) &&
        std::all_of(firstTarget + 1, route->end(), [&](const Json& entry) { return hasType(entry, 1); }))
        ++firstTarget;

    std::vector<Waypoint> points;
    points.reserve(static_cast<std::size_t>(route->end() - firstTarget));
    for (auto it = firstTarget; it != route->end(); ++it) {
        const auto& point = it->at("point");
        // The game stores horizontal map coordinates at 1/150 world scale.
        // Its terrain height is not a truck altitude; projection uses X and Z only.
        const double x = point.at("x").get<double>() * 150.0;
        const double z = point.at("z").get<double>() * 150.0;
        if (!std::isfinite(x) || !std::isfinite(z) ||
            std::abs(x) > std::numeric_limits<float>::max() || std::abs(z) > std::numeric_limits<float>::max())
            throw std::runtime_error("Invalid waypoint");
        points.push_back({{static_cast<float>(x), 0.f, static_cast<float>(z)}});
    }
    return points;
}
}

NativeRouteSave::NativeRouteSave(fs::file_time_type entered) : entered_(entered) {}

std::optional<NativeRouteSave::FileStamp> NativeRouteSave::Stat(const fs::path& path) {
    std::error_code ec;
    auto time = fs::last_write_time(path, ec);
    if (ec) return {};
    auto size = fs::file_size(path, ec);
    if (ec) return {};
    return FileStamp{time, size};
}

NativeRouteSave::Snapshot NativeRouteSave::Read(const fs::path& directory, const std::string& level, int slot) {
    static const auto empty = std::make_shared<const std::vector<Waypoint>>();
    source_.clear();
    if (directory.empty() || level.empty() || slot < -1 || slot >= 4) return empty;
    if (lastDirectory_ != directory) {
        *this = NativeRouteSave(entered_);
        lastDirectory_ = directory;
    }
    std::array<fs::path, 4> paths;
    std::array<std::optional<FileStamp>, 4> stamps;
    std::array<bool, 4> present{};
    int count = 0, lone = -1, recent = -1, changedCount = 0;
    int update = -1, updates = 0;
    for (int i = 0; i < 4; ++i) {
        paths[i] = directory / (i ? "CompleteSave" + std::to_string(i) + ".cfg" : "CompleteSave.cfg");
        stamps[i] = Stat(paths[i]);
        present[i] = stamps[i].has_value();
        if (!present[i]) continue;
        ++count;
        lone = i;
        if (stamps[i]->time >= entered_) {
            ++changedCount;
            recent = i;
            if (scanned_ && (!previousStamps_[i] || !(*previousStamps_[i] == *stamps[i]))) {
                ++updates;
                update = i;
            }
        }
    }
    // Never choose among old saves just because one is newer or has a matching map.
    if (count > 1 || (scanned_ && present != lastPresent_)) requireRecentSave_ = true;
    scanned_ = true;
    lastPresent_ = present;
    previousStamps_ = stamps;
    if (updates) observedSlot_ = updates == 1 ? update : -1;
    if (observedSlot_ >= 0 && !present[observedSlot_]) observedSlot_ = -1;
    if (slot < 0) {
        if (!requireRecentSave_ && count == 1) slot = lone;
        else if (observedSlot_ >= 0) slot = observedSlot_;
        else if (changedCount == 1) slot = recent;
    }
    if (slot < 0 || !present[slot]) return empty;
    const auto& path = paths[slot];
    try {
        // Windows timestamps alone do not prove that the contents are unchanged (in-place writes
        // or a replacement with preserved metadata). Read bytes on the worker; parse only changes.
        auto contents = ReadSave(path, stamps[slot]->size);
        auto after = Stat(path);
        if (!after || !(*after == *stamps[slot])) return empty;
        if (cachedPath_ != path || cachedLevel_ != level || cachedContents_ != contents) {
            auto result = std::make_shared<const std::vector<Waypoint>>(ParseRoute(contents, path, level));
            cached_ = std::move(result);
            cachedContents_ = std::move(contents);
            cachedPath_ = path;
            cachedLevel_ = level;
        }
        source_ = path;
        return cached_;
    } catch (const std::exception&) {
        // A missing / truncated autosave is retried and must never surface an old route.
        return empty;
    }
}

NativeRouteProgress::NativeRouteProgress()
    : saved_(std::make_shared<const std::vector<Waypoint>>()), remaining_(saved_) {}

bool NativeRouteProgress::SetSaved(Snapshot points) {
    if (points == saved_ || std::equal(points->begin(), points->end(), saved_->begin(), saved_->end(), SamePoint))
        return false;
    // If an autosave merely caught up with already observed arrivals, keep any later arrivals.
    const auto consumed = saved_->size() - remaining_->size();
    std::size_t stillConsumed = 0;
    if (points->size() < saved_->size()) {
        const auto removed = saved_->size() - points->size();
        if (removed < consumed && std::equal(points->begin(), points->end(), saved_->begin() + removed, SamePoint))
            stillConsumed = consumed - removed;
    }
    saved_ = std::move(points);
    remaining_ = stillConsumed ? std::make_shared<const std::vector<Waypoint>>(saved_->begin() + stillConsumed, saved_->end()) : saved_;
    BreakMotion();
    return true;
}

bool NativeRouteProgress::Observe(std::uintptr_t identity, float x, float z, Clock::time_point now) {
    if (!identity || !std::isfinite(x) || !std::isfinite(z) || remaining_->empty()) {
        BreakMotion();
        return false;
    }
    // Require a continuous approach from outside a small radius. Spawning on a target,
    // a garage recovery, a change of truck or a stalled renderer is not a witnessed arrival.
    constexpr float arrivalRadius = 4.f;
    const auto& target = remaining_->front().world;
    const auto elapsed = now - previousTime_;
    const bool continuous = identity_ == identity && elapsed > Clock::duration::zero() &&
                            elapsed <= std::chrono::milliseconds(400) &&
                            std::hypot(x - previousX_, z - previousZ_) <= 12.f;
    const bool arrived = continuous && std::hypot(previousX_ - target[0], previousZ_ - target[2]) > arrivalRadius &&
                         std::hypot(x - target[0], z - target[2]) <= arrivalRadius;
    identity_ = identity;
    previousX_ = x;
    previousZ_ = z;
    previousTime_ = now;
    if (arrived) {
        remaining_ = std::make_shared<const std::vector<Waypoint>>(remaining_->begin() + 1, remaining_->end());
        BreakMotion(); // A second target requires a separate approach.
    }
    return arrived;
}
} // namespace snowmap::game
