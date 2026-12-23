#pragma once
#include <cstddef>
#include <cstdint>

namespace snowmap::game {

// The current chassis transform stores its three model axes in world
// coordinates as consecutive float4s, followed by the world position.
struct ChassisTransform {
    float forward[4];  // local +X
    float up[4];       // local +Y
    float left[4];     // local +Z
    float position[3];
};

/// Thread-safe snapshot of the tracked truck.
struct PlayerSnapshot
{
    float eye_world[3] = {0, 0, 0};
    float heading_rad  = 0.f; // atan2(world Z, world X), measured from east toward north
    bool  heading_valid = false;
    bool  valid        = false;
    uint64_t stamp     = 0;
};

/// Centralized access to the latest truck position and heading.
class PlayerState
{
public:
    /// Return the most recent snapshot.
    static PlayerSnapshot Current();
    /// Publish the truck position and the horizontal bearing of its model's forward axis.
    static bool UpdateFromChassis(const ChassisTransform& chassis);
    /// Discard the last position on a missed sample or a level change.
    static void Clear();
};

} // namespace snowmap::game
