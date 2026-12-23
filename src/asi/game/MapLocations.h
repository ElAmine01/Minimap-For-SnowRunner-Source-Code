#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace snowmap {

enum class LocationKind { Garage, Service, Fuel, Task, Contract, Contest, Watchtower, Gateway, Warehouse, TrailerStore, Upgrade, Timber, CargoSites, Count };

struct MapLocation {
    float x, z;
    LocationKind kind;
    std::string label;
    std::string iconId;
};

class MapLocations {
public:
    // Returns a shared immutable snapshot. The first call schedules a local archive read.
    static std::shared_ptr<const std::vector<MapLocation>> ForLevel(const std::string& levelId);

    // Reads a stock level archive. Used by the worker and the offline format test.
    static std::vector<MapLocation> ReadArchive(const std::filesystem::path& pak);
};

} // namespace snowmap
