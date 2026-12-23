#include "../../src/asi/core/Config.h"
#include <nlohmann/json.hpp>
#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>

namespace {
using snowmap::Config;
using snowmap::LocationKind;
using nlohmann::json;

struct Filter { const char* key; LocationKind kind; };
constexpr std::array<Filter, 13> filters{{
    {"garages", LocationKind::Garage}, {"service", LocationKind::Service},
    {"fuel", LocationKind::Fuel}, {"tasks", LocationKind::Task},
    {"contracts", LocationKind::Contract}, {"contests", LocationKind::Contest},
    {"watchtowers", LocationKind::Watchtower}, {"gateways", LocationKind::Gateway},
    {"warehouses", LocationKind::Warehouse}, {"trailer_stores", LocationKind::TrailerStore},
    {"upgrades", LocationKind::Upgrade}, {"timber", LocationKind::Timber}, {"cargo_sites", LocationKind::CargoSites}
}};

void Check(bool ok, const std::string& message) {
    if (!ok) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

json Read(const char* path) {
    std::ifstream input(path);
    return json::parse(input);
}

void TestOptions(const char* path) {
    // Pre-filter installations acquire defaults on the first load.
    { std::ofstream(path) << R"({"size_px":400,"waypoint_key":119})"; }
    Config legacy;
    Check(legacy.LoadFromFile(path) && legacy.size_px == 400 && legacy.waypoint_key == 119,
          "legacy options did not load");
    for (bool enabled : legacy.map_icons) Check(enabled, "legacy category disabled");
    Check(legacy.show_game_route && legacy.blip_show_waypoints, "legacy waypoints disabled");

    // Isolate each category. Test all combinations of native route, F8 pins and map rotation.
    for (const auto& only : filters) {
        for (int mask = 0; mask < 8; ++mask) {
            const bool route = (mask & 1) != 0;
            const bool pins = (mask & 2) != 0;
            const int slot = mask % 5 - 1;
            const bool rotate = (mask & 4) != 0;
            json options{{"show_game_route", route}, {"blip_show_waypoints", pins},
                         {"rotate_with_player", rotate}, {"waypoint_key", 119}, {"game_route_slot", slot}};
            for (const auto& filter : filters) options["map_icons"][filter.key] = filter.kind == only.kind;
            { std::ofstream(path) << options.dump(); }
            Config loaded;
            loaded.show_game_route = !route;
            loaded.blip_show_waypoints = !pins;
            loaded.rotate_with_player = !rotate;
            for (const auto& filter : filters) {
                loaded.map_icons[static_cast<std::size_t>(filter.kind)] = filter.kind != only.kind;
            }
            Check(loaded.LoadFromFile(path), "cannot reload fixture");
            Check(loaded.show_game_route == route && loaded.blip_show_waypoints == pins &&
                  loaded.rotate_with_player == rotate && loaded.waypoint_key == 119 && loaded.game_route_slot == slot,
                  "route, F8 and rotation are not independent");
            for (const auto& filter : filters) {
                Check(loaded.map_icons[static_cast<std::size_t>(filter.kind)] == (filter.kind == only.kind),
                      std::string("incorrect loaded category ") + filter.key);
            }
            Check(loaded.SaveToFile(path), "cannot save options");
            const auto saved = Read(path);
            for (const auto* key : {"map_icons", "blip_show_waypoints", "show_game_route",
                                    "rotate_with_player", "waypoint_key", "game_route_slot"}) {
                Check(saved.at(key) == options.at(key), std::string("round-trip changed ") + key);
            }
        }
    }
}

void TestLayout(const char* path) {
    Config cfg;
    for (const auto& dimensions : std::array<std::array<int, 2>, 3>{{{1920,1080}, {3440,1440}, {800,600}}}) {
        for (auto anchor : {Config::TopLeft, Config::TopRight, Config::BottomLeft, Config::BottomRight}) {
            cfg.size_px = 256;
            cfg.position_x = 37;
            cfg.position_y = 63;
            cfg.anchor = anchor;
            Check(cfg.SaveToFile(path), "cannot save layout");
            Config loaded;
            Check(loaded.LoadFromFile(path) && loaded.anchor == anchor, "corner changed after reload");
            auto p = loaded.Placement(dimensions[0], dimensions[1]);
            Check(p.size == 256 && p.inset_x == 37 && p.inset_y == 63, "size or inset changed");
            const int nearX = (anchor == Config::TopLeft || anchor == Config::BottomLeft)
                ? p.x : dimensions[0] - p.x - p.size;
            const int nearY = (anchor == Config::TopLeft || anchor == Config::TopRight)
                ? p.y : dimensions[1] - p.y - p.size;
            Check(nearX == 37 && nearY == 63, "wrong corner or viewport edge");
        }
    }
    cfg.anchor = Config::BottomRight;
    cfg.position_x = std::numeric_limits<int>::max();
    cfg.position_y = -100;
    cfg.size_px = -300;
    auto p = cfg.Placement(1920, 1080);
    Check(p.size == 64 && p.inset_x == 1856 && p.inset_y == 0 &&
          p.x == 0 && p.y == 1016, "negative size and out-of-range insets");
    cfg.size_px = std::numeric_limits<int>::max();
    p = cfg.Placement(3440, 1440);
    Check(p.size == 1440 && p.x == 0 && p.y == 0 && p.inset_x == 2000, "oversize on ultrawide");
    cfg.position_x = -5;
    cfg.position_y = 5000;
    p = cfg.Placement(320, 240);
    Check(p.size == 240 && p.x == 80 && p.y == 0, "size must fit a small monitor");
    cfg.size_px = -1;
    p = cfg.Placement(37, 19);
    Check(p.size == 19 && p.x == 18 && p.y == 0, "viewport smaller than minimum size");
}
} // namespace

int main(int argc, char** argv) {
    Check(argc == 2, "provide scratch JSON path");
    TestOptions(argv[1]);
    TestLayout(argv[1]);
}
