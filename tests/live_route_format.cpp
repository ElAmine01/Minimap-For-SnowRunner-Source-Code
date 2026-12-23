#include "../src/asi/game/LiveRouteData.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

using namespace snowmap::game::live_route_detail;
using snowmap::game::Waypoint;

namespace {
// The synthetic identifiers address only objects in this fixture.
constexpr std::uint64_t listId = 0x10000;
constexpr std::uint64_t firstId = 0x20000;
constexpr std::uint64_t spacing = 0x100;

struct Fixture {
    Header header{listId, 0, 8};
    std::vector<Entry> entries;
    std::vector<Target> targets;
    int headerReads = 0;
    bool changeCount = false;
    bool moveOnSecondRead = false;
    bool failTargets = false;

    void Add(float x, float z) {
        const auto id = firstId + targets.size() * spacing;
        entries.push_back({id, {0, 0}});
        targets.push_back({1, {x, 0.25f, z}});
        header.count = static_cast<std::int32_t>(entries.size());
    }

    bool ReadHeader(Header& out) {
        out = header;
        if (++headerReads > 1 && changeCount) --out.count;
        return true;
    }

    bool ReadEntries(std::uint64_t id, std::size_t count, Entry* out) {
        if (id != listId || count > entries.size()) return false;
        std::copy_n(entries.begin(), count, out);
        return true;
    }

    bool ReadTarget(std::uint64_t id, Target& out) {
        if (failTargets || id < firstId || (id - firstId) % spacing != 0) return false;
        const auto index = (id - firstId) / spacing;
        if (index >= targets.size()) return false;
        out = targets[static_cast<std::size_t>(index)];
        if (moveOnSecondRead && headerReads >= 3 && index == 1) out.position[2] += 1.f;
        return true;
    }
};

bool At(const Waypoint& point, float x, float z) {
    return std::abs(point.world[0] - x) < 0.001f && point.world[1] == 0.f &&
           std::abs(point.world[2] - z) < 0.001f;
}
}

int main() {
    Fixture list;
    // Active level in the verified build, including the state after the last removal.
    list.header = {0, 0, 0};
    const auto released = ReadStable(list);
    assert(released && released->empty());
    list.header = {0, 0, 8};
    assert(!ReadStable(list)); // inconsistent partial release must not clear the display
    list.header = {listId, 0, 8};
    auto empty = ReadStable(list);
    assert(empty && empty->empty());

    list.Add(1.f, -2.f); // player origin
    auto originOnly = ReadStable(list);
    assert(originOnly && originOnly->empty());
    list.Add(-1.25f, 3.5f);
    list.Add(1.f, -2.f); // a genuine target placed at the exact same point as the player
    const auto placed = ReadStable(list);
    assert(placed && placed->size() == 2);
    assert(At((*placed)[0], -187.5f, 525.f) && At((*placed)[1], 150.f, -300.f));

    const auto anchorId = list.entries[0].taggedObject;
    list.entries[0].taggedObject = 0;
    const auto noAnchor = ReadStable(list);
    assert(noAnchor && noAnchor->size() == 2);
    assert(At((*noAnchor)[0], -187.5f, 525.f) && At((*noAnchor)[1], 150.f, -300.f));
    list.entries[0].taggedObject = anchorId;
    list.targets[0].flags = 0; // the player origin has been disposed
    const auto retiredAnchor = ReadStable(list);
    assert(retiredAnchor && retiredAnchor->size() == 2);
    assert(At((*retiredAnchor)[0], -187.5f, 525.f) && At((*retiredAnchor)[1], 150.f, -300.f));
    list.targets[1].flags = 0; // a retired destination is still an incomplete snapshot
    assert(!ReadStable(list));
    list.targets[0].flags = list.targets[1].flags = 1;

    list.targets[0].position[0] = 4.f;
    list.targets[1].position[2] = 2.f;
    const auto moved = ReadStable(list);
    assert(moved && moved->size() == 2 && At((*moved)[0], -187.5f, 300.f));
    assert(At((*moved)[1], 150.f, -300.f));
    std::swap(list.entries[1], list.entries[2]);
    const auto reordered = ReadStable(list);
    assert(reordered && reordered->size() == 2);
    assert(At((*reordered)[0], 150.f, -300.f) && At((*reordered)[1], -187.5f, 300.f));

    list.headerReads = 0;
    list.changeCount = true;
    assert(!ReadStable(list));
    list.changeCount = false;
    list.headerReads = 0;
    list.moveOnSecondRead = true;
    assert(!ReadStable(list));
    list.moveOnSecondRead = false;
    list.failTargets = true;
    assert(!ReadStable(list));
    list.failTargets = false;
    list.targets[1].position[0] = std::numeric_limits<float>::quiet_NaN();
    assert(!ReadStable(list));

    list.header.count = 0;
    const auto cleared = ReadStable(list);
    assert(cleared && cleared->empty());
    assert(placed->size() == 2 && At((*placed)[0], -187.5f, 525.f));
}
