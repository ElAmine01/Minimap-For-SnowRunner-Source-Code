#include "../src/asi/game/PlayerState.h"
#include <cmath>
#include <cstdlib>
#include <iostream>

using snowmap::game::ChassisTransform;
using snowmap::game::PlayerState;

namespace {

void Require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void ExpectBearing(const ChassisTransform& pose, float degrees, const char* name) {
    constexpr float pi = 3.14159265359f;
    Require(PlayerState::UpdateFromChassis(pose), name);
    const auto sample = PlayerState::Current();
    Require(sample.valid && sample.heading_valid, name);
    const float error = std::remainder(sample.heading_rad - degrees * pi / 180.f, 2.f * pi);
    Require(std::abs(error) < 0.0001f, name);
    for (int i = 0; i < 3; ++i) Require(sample.eye_world[i] == pose.position[i], name);
}

} // namespace

int main() {
    // GMC 9500, Michigan. The saved pose has local +X east and local +Z north.
    ChassisTransform gmc{{1,0,0,0}, {0,1,0,0}, {0,0,1,0}, {-165.1f,27.06f,-878.29f}};
    ExpectBearing(gmc, 0.f, "GMC nose points east");
    ExpectBearing(gmc, 0.f, "standing still preserves heading");
    gmc.position[0] -= 10.f;
    ExpectBearing(gmc, 0.f, "reversing west leaves the nose pointing east");

    // TUZ 166, Quarry. XYZ axes come from its serialized level transform.
    ChassisTransform tuz{{-0.777023f,-0.192104f,-0.599443f,0},
                         {-0.152102f, 0.981375f,-0.117341f,0},
                         { 0.610820f, 0.f,      -0.791770f,0},
                         {392.571014f,13.561741f,-459.979004f}};
    ExpectBearing(tuz, -142.3512f, "inclined TUZ nose points southwest");

    ChassisTransform onSide{{0,0,1,0}, {1,0,0,0}, {0,1,0,0}, {5,2,7}};
    ExpectBearing(onSide, 90.f, "rolled 90 degrees with the nose north");
    ChassisTransform onRoof{{0,0,-1,0}, {0,-1,0,0}, {-1,0,0,0}, {5,2,7}};
    ExpectBearing(onRoof, -90.f, "upside down with the nose south");

    ChassisTransform vertical{{0,1,0,0}, {-1,0,0,0}, {0,0,1,0}, {5,2,7}};
    Require(PlayerState::UpdateFromChassis(vertical), "vertical position is usable");
    const auto sample = PlayerState::Current();
    Require(sample.valid && !sample.heading_valid, "vertical nose has no horizontal bearing");
    gmc.forward[0] = 0.f;
    gmc.forward[2] = 1.f;
    Require(PlayerState::UpdateFromChassis(gmc), "valid position despite an incomplete basis");
    Require(!PlayerState::Current().heading_valid, "duplicate axes must not supply a bearing");
    PlayerState::Clear();
    Require(!PlayerState::Current().valid, "reset clears the old truck");
    return EXIT_SUCCESS;
}
