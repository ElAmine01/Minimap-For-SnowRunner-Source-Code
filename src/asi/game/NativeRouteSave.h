#pragma once

#include "Waypoints.h"
#include <array>
#include <chrono>
#include <filesystem>
#include <optional>
#include <string>

namespace snowmap::game {

std::filesystem::path SteamSaveDirectory();

/// Used by one background reader for one visit to a level. Steam stores four slots.
class NativeRouteSave {
public:
    using Snapshot = std::shared_ptr<const std::vector<Waypoint>>;
    explicit NativeRouteSave(std::filesystem::file_time_type entered);
    /// Empty if the current read could not identify a complete save for this slot.
    const std::filesystem::path& Source() const { return source_; }
    Snapshot Read(const std::filesystem::path& directory, const std::string& level, int slot);

private:
    struct FileStamp {
        std::filesystem::file_time_type time;
        std::uintmax_t size;
        bool operator==(const FileStamp& other) const { return time == other.time && size == other.size; }
    };
    static std::optional<FileStamp> Stat(const std::filesystem::path& path);
    std::filesystem::file_time_type entered_;
    std::filesystem::path lastDirectory_, cachedPath_;
    std::string cachedLevel_;
    std::array<bool, 4> lastPresent_{};
    std::array<std::optional<FileStamp>, 4> previousStamps_{};
    int observedSlot_ = -1;
    bool scanned_ = false, requireRecentSave_ = false;
    std::filesystem::path source_;
    std::string cachedContents_;
    Snapshot cached_;
};

/// Applies observed arrivals only to the displayed route; the game owns the saved list.
class NativeRouteProgress {
public:
    using Snapshot = NativeRouteSave::Snapshot;
    using Clock = std::chrono::steady_clock;
    NativeRouteProgress();
    bool SetSaved(Snapshot points);
    bool Observe(std::uintptr_t identity, float x, float z, Clock::time_point now);
    void BreakMotion() { identity_ = 0; }
    Snapshot Remaining() const { return remaining_; }
    Snapshot Saved() const { return saved_; }
private:
    Snapshot saved_, remaining_;
    std::uintptr_t identity_ = 0;
    float previousX_ = 0.f, previousZ_ = 0.f;
    Clock::time_point previousTime_{};
};

} // namespace snowmap::game
