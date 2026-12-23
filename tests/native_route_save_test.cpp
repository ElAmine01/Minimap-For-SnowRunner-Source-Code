// Run with the source checkout's nlohmann/json single_include on the include path.
// Optional arguments read a real Steam remote directory, level and explicit 0-based slot.
#include "../src/asi/game/NativeRouteSave.h"
#include <cassert>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

using snowmap::game::NativeRouteSave;
using snowmap::game::NativeRouteProgress;
using snowmap::game::Waypoint;
namespace fs = std::filesystem;
using Time = fs::file_time_type;
using namespace std::chrono_literals;

static void Write(const fs::path& path, const std::string& data, Time time) {
    std::ofstream out(path, std::ios::binary);
    out.write(data.data(), data.size());
    out.put('\0'); // Actual Steam saves have a trailing NUL.
    out.close();
    fs::last_write_time(path, time);
}

static std::string Save(const fs::path& path, const std::string& points) {
    return "{\"" + path.stem().string() +
        "\":{\"SslValue\":{\"lastLoadedLevel\":\"level_A\",\"waypoints\":{\"level_A\":" +
        points + ",\"level_B\":[{\"point\":{\"x\":98,\"z\":99}}]}}}}";
}

static void CheckRouteOrigin(const fs::path& directory, const fs::path& path, Time now) {
    // Taimyr 44.2: the KHAN's saved transform is (818.1672, 21.6516, 604.3912).
    // The full-size map showed two targets, the nearest at 95m. The former reader
    // also listed the GPS origin as a third target, 9m from the player.
    const std::string origin = R"({"type":0,"point":{"x":5.454448223114014,"y":0.1443442404270172,"z":4.0292744636535645}})";
    const std::string next = R"({"type":1,"point":{"x":5.042813777923584,"y":0.1517171859741211,"z":4.504249572753906}})";
    const std::string end = R"({"type":1,"point":{"x":4.44914,"z":4.11830}})";
    NativeRouteSave reader(now);
    auto read = [&](const std::string& entries) {
        Write(path, Save(path, "[" + entries + "]"), now);
        return reader.Read(directory, "level_A", 0);
    };
    const auto chain = read(origin + "," + next + "," + end);
    assert(chain->size() == 2);
    assert(std::abs(chain->front().world[0] - 756.422f) < 0.002f);
    assert(std::abs(chain->front().world[2] - 675.637f) < 0.002f);
    assert(std::abs(chain->back().world[0] - 667.371f) < 0.002f);
    assert(std::abs(chain->back().world[2] - 617.745f) < 0.002f);
    assert(read(origin + "," + next)->size() == 1);

    // Keep an actual target even if the player placed it at the origin's coordinates.
    const std::string atTruck = R"({"type":1,"point":{"x":5.454448223114014,"z":4.0292744636535645}})";
    const auto colocated = read(origin + "," + atTruck);
    assert(colocated->size() == 1 && std::abs(colocated->front().world[0] - 818.167f) < 0.002f);

    // Updating only the saved start must not restore a destination already passed.
    NativeRouteProgress progress;
    assert(progress.SetSaved(chain));
    auto tick = NativeRouteProgress::Clock::now();
    assert(!progress.Observe(1, 750.f, 675.637f, tick));
    assert(progress.Observe(1, 755.f, 675.637f, tick + 10ms));
    const std::string movedStart = R"({"type":0,"point":{"x":5.1,"z":4.2}})";
    assert(!progress.SetSaved(read(movedStart + "," + next + "," + end)));
    assert(progress.Remaining()->size() == 1);
    assert(read(origin)->size() == 1);
    assert(read(next + "," + end)->size() == 2);
    assert(read(origin + "," + origin)->size() == 2); // another real save layout
    assert(read(origin + "," + next + "," + origin)->size() == 3);
    assert(read(origin + R"(,{"point":{"x":5,"z":1}})")->size() == 2);
}

static void CheckArrivals() {
    using Snapshot = NativeRouteProgress::Snapshot;
    auto points = [](std::initializer_list<float> xs) -> Snapshot {
        auto result = std::make_shared<std::vector<Waypoint>>();
        for (auto x : xs) result->push_back({{x, 0.f, 0.f}});
        return result;
    };
    NativeRouteProgress route;
    auto now = NativeRouteProgress::Clock::now();
    auto at = [&](unsigned id, float x, auto dt) {
        now += dt;
        return route.Observe(id, x, 0.f, now);
    };
    assert(route.SetSaved(points({10, 20, 30})));
    assert(!at(1, 10.f, 10ms)); // starting on a genuine destination does not erase it
    assert(!at(1, 17.f, 10ms)); // second target is never cleared out of order
    assert(!at(2, 10.f, 10ms)); // a newly selected truck inside the radius
    assert(!at(2, -15.f, 10ms));
    assert(!at(2, 10.f, 10ms)); // recovery or teleport
    assert(!at(2, 4.f, 10ms));
    assert(!at(2, 10.f, 2s)); // unobserved, e.g. pause menu
    assert(!at(2, 4.f, 10ms));
    assert(at(2, 8.f, 10ms)); // continuous approach into the next point's radius
    auto afterArrival = route.Remaining();
    assert(afterArrival->size() == 2 && (*afterArrival)[0].world[0] == 20.f);
    assert(!route.SetSaved(points({10, 20, 30})) && route.Remaining() == afterArrival);
    assert(!at(2, 15.f, 10ms) && at(2, 18.f, 10ms));
    assert(route.SetSaved(points({20, 30}))); // autosave catches up only with target 10
    assert(route.Remaining()->size() == 1 && (*route.Remaining())[0].world[0] == 30.f);
    assert(route.SetSaved(points({20, 40}))); // edited route of same length discards inference
    assert(route.Remaining()->size() == 2);
    assert(!at(2, 15.f, 10ms));
    route.BreakMotion();
    assert(!at(2, 20.f, 10ms));
    assert(route.SetSaved(points({})));
    assert(route.Remaining()->empty());
}

int main(int argc, char** argv) {
    CheckArrivals();
    const auto now = Time::clock::now();
    const auto base = fs::temp_directory_path() /
        ("snowmap-route-test-" + std::to_string(now.time_since_epoch().count()));
    fs::create_directory(base);
    const auto first = base / "CompleteSave.cfg", second = base / "CompleteSave2.cfg";
    CheckRouteOrigin(base, first, now);
    const std::string points = R"([{"point":{"x":4.585,"y":0.2,"z":-2.347},"type":1},{"point":{"x":-0.125,"z":1.5},"type":1}])";
    Write(first, Save(first, points), now - 1h);
    NativeRouteSave reader(now);
    auto route = reader.Read(base, "level_A", -1);
    assert(route->size() == 2);
    assert(std::abs((*route)[0].world[0] - 687.75f) < 0.001f);
    assert(std::abs((*route)[0].world[2] + 352.05f) < 0.001f);
    assert((*route)[1].world[2] == 225.f);
    assert(route == reader.Read(base, "level_A", -1));
    // Keep this reader running while the same fixture changes A -> B -> empty.
    // In-place replacement with identical length and last-write time used to go undetected forever.
    NativeRouteProgress displayed;
    assert(displayed.SetSaved(route));
    auto moved = points;
    moved.replace(moved.find("4.585"), 5, "5.585");
    Write(first, Save(first, moved), now - 1h);
    assert(displayed.SetSaved(reader.Read(base, "level_A", -1)));
    assert(displayed.Remaining()->size() == 2 && std::abs((*displayed.Remaining())[0].world[0] - 837.75f) < 0.001f);
    Write(first, Save(first, "[]"), now - 1h);
    assert(displayed.SetSaved(reader.Read(base, "level_A", -1)) && displayed.Remaining()->empty());
    assert(reader.Read(base, "level_B", -1)->empty());
    Write(first, Save(first, "[]"), now - 20s);
    assert(reader.Read(base, "level_A", -1)->empty());
    Write(first, "{", now - 18s);
    assert(reader.Read(base, "level_A", -1)->empty());
    Write(first, Save(first, points), now - 15s);
    assert(reader.Read(base, "level_A", -1)->size() == 2);
    Write(second, Save(second, points), now - 4h);
    assert(reader.Read(base, "level_A", -1)->empty()); // two old slots on the same map
    assert(reader.Read(base, "level_A", 2)->size() == 2); // numbered JSON root
    Write(second, Save(second, points), now + 1s);
    assert(reader.Read(base, "level_A", -1)->size() == 2);
    Write(second, Save(second, R"([{"point":{"x":2}}])"), now + 2s);
    assert(reader.Read(base, "level_A", -1)->empty());
    fs::remove(second);
    assert(reader.Read(base, "level_A", -1)->empty()); // no takeover by an old slot
    Write(first, Save(first, points), now + 5s);
    Write(second, Save(second, "[]"), now + 5s);
    assert(reader.Read(base, "level_A", -1)->empty()); // two writes at once -> ambiguous
    Write(first, Save(first, points), now + 7s);
    assert(reader.Read(base, "level_A", -1)->size() == 2); // later single writer resolves it
    fs::remove(second);
    fs::remove(first);
    fs::remove(base);
    std::cout << "Native route save regression checks passed.\n";
    if (argc == 4) {
        NativeRouteSave actual(now);
        const auto actualRoute = actual.Read(argv[1], argv[2], std::stoi(argv[3]));
        std::cout << "Actual saved points: " << actualRoute->size() << '\n';
        for (const auto& wp : *actualRoute)
            std::cout << wp.world[0] << " " << wp.world[2] << '\n';
    }
}
