#pragma once
#include "../game/MapLocations.h"
#include <array>
#include <cstddef>

namespace snowmap {

struct MapIconStyle {
    LocationKind kind;
    const char* key;
    const char* label;
    const char* preview_id;
};

inline constexpr std::array<MapIconStyle, static_cast<std::size_t>(LocationKind::Count)> kMapIcons{{
    {LocationKind::Garage,      "garages",       "Garages",         "garageImg30"},
    {LocationKind::Service,     "service",       "Repair stations", "serviceHubImg30"},
    {LocationKind::Fuel,        "fuel",          "Fuel stations",   "fuelStationImg30"},
    {LocationKind::Task,        "tasks",         "Tasks",           "taskImg30"},
    {LocationKind::Contract,    "contracts",     "Contract sites",  "GemeindeferwaltungGrunthal30"},
    {LocationKind::Contest,     "contests",      "Contests",        "contestImg30"},
    {LocationKind::Watchtower,  "watchtowers",   "Watchtowers",     "watchTowerImg30"},
    {LocationKind::Gateway,     "gateways",      "Gateways",        "gatewayImg30"},
    {LocationKind::Warehouse,   "warehouses",    "Warehouses",      "townStorage30"},
    {LocationKind::TrailerStore,"trailer_stores","Trailer stores",  "trailerShopImg30"},
    {LocationKind::Upgrade,     "upgrades",      "Upgrades",        "upgradeCreateImg30"},
    {LocationKind::Timber,      "timber",        "Logging sites",   "lumberjackImg30"},
    {LocationKind::CargoSites,  "cargo_sites",   "Cargo & production sites", "factoryImg30"}
}};

static_assert([]() constexpr {
    for (std::size_t i = 0; i < kMapIcons.size(); ++i)
        if (static_cast<std::size_t>(kMapIcons[i].kind) != i) return false;
    return true;
}(), "Icon settings must follow LocationKind order");

} // namespace snowmap
