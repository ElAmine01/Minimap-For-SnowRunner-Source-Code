#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace snowmap::game {

struct Waypoint {
    float world[3] = {0.f, 0.f, 0.f};
};

class Waypoints {
public:
    /// Mod-local pins. Clear() affects these pins only.
    static void Add(float x, float y, float z);
    static void Clear();
    static std::vector<Waypoint> All();
    static size_t Count();
    static void OnLevelChanged(const std::string& level);
    /// Called even when the map cannot be drawn. All file access runs off the render thread.
    static void RefreshNative(int slot = -1, bool force = false);
    static void ObserveTruck(std::uintptr_t truckIdentity, float x, float z);
    static const char* NativeSource();
    /// Ordered remaining targets. The shared snapshot stays valid across updates.
    static std::shared_ptr<const std::vector<Waypoint>> Native();
};

} // namespace snowmap::game
