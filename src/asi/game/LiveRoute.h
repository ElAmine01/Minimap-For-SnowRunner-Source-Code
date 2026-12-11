#pragma once

#include "Waypoints.h"

#include <optional>
#include <vector>

namespace snowmap::game {

// Call once on a background worker; validates the installed executable before publishing the reader.
void InitializeLiveRoute();

// Call only while on an active driving level.
// nullopt means no trustworthy reading. An engaged empty vector means no native targets.
std::optional<std::vector<Waypoint>> ReadLiveRoute();

} // namespace snowmap::game
