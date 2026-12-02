#include "PlayerState.h"
#include <algorithm>
#include <cmath>
#include <mutex>

namespace snowmap::game {
namespace {

std::mutex g_mu;
PlayerSnapshot g_snap;
uint64_t g_stamp = 0;

float Dot(const float a[3], const float b[3]) {
    return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}

bool IsUnitVector(const float v[3]) {
    const float squared = Dot(v, v);
    return squared >= 0.9f && squared <= 1.1f;
}

} // namespace

PlayerSnapshot PlayerState::Current() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_snap;
}

bool PlayerState::UpdateFromChassis(const ChassisTransform& chassis) {
    std::lock_guard<std::mutex> lk(g_mu);
    for (float v : chassis.position) {
        if (!std::isfinite(v)) {
            g_snap = {};
            return false;
        }
    }
    if (!IsUnitVector(chassis.left)) {
        g_snap = {};
        return false;
    }

    // Model +X points through the nose. Its horizontal projection also works
    // when the truck rolls onto its side or travels in reverse.
    const float* forward = chassis.forward;
    const bool basisValid = IsUnitVector(forward) && IsUnitVector(chassis.up) &&
                            std::abs(Dot(forward, chassis.up)) < 0.1f &&
                            std::abs(Dot(forward, chassis.left)) < 0.1f &&
                            std::abs(Dot(chassis.up, chassis.left)) < 0.1f;
    std::copy_n(chassis.position, 3, g_snap.eye_world);
    g_snap.heading_valid = basisValid && std::hypot(forward[0], forward[2]) >= 0.0001f;
    g_snap.heading_rad = g_snap.heading_valid ? std::atan2(forward[2], forward[0]) : 0.f;
    g_snap.valid = true;
    g_snap.stamp = ++g_stamp;
    return true;
}

void PlayerState::Clear() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_snap = {};
}

} // namespace snowmap::game
