#include "../src/asi/game/LiveRoute.h"
#include "../src/asi/game/NativeRouteSave.h"
#include "../src/asi/core/Logger.h"

#include <cassert>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

using snowmap::game::Waypoint;
using snowmap::game::Waypoints;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {
using Route = std::vector<Waypoint>;
std::optional<Route> live;
unsigned liveReads = 0;
fs::path directory;
std::mutex gate;
std::condition_variable changed;
bool holdSaveRead = false;
bool saveReadStarted = false;

bool Source(const char* expected) {
    return std::string(Waypoints::NativeSource()) == expected;
}

bool Shows(std::initializer_list<float> xs) {
    const auto points = Waypoints::Native();
    if (points->size() != xs.size()) return false;
    auto current = points->begin();
    for (float x : xs) {
        if (current->world[0] != x) return false;
        ++current;
    }
    return true;
}

template <class Predicate>
bool Eventually(Predicate ready) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!ready()) {
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(5ms);
    }
    return true;
}

void Save(const std::string& level, int x) {
    std::ofstream out(directory / "CompleteSave.cfg", std::ios::binary);
    out << "{\"CompleteSave\":{\"SslValue\":{\"lastLoadedLevel\":\"" << level
        << "\",\"waypoints\":{\"" << level << "\":[{\"point\":{\"x\":" << x
        << ",\"z\":2}}]}}}}";
    out.put('\0');
    out.close();
    assert(out);
}
}

// The public Waypoints implementation and save parser run unchanged. Only the two
// external data sources are replaced, so this executable cannot read any game state.
std::optional<Route> snowmap::game::ReadLiveRoute() {
    ++liveReads;
    return live;
}

fs::path snowmap::game::SteamSaveDirectory() {
    std::unique_lock<std::mutex> lock(gate);
    saveReadStarted = true;
    changed.notify_all();
    changed.wait(lock, [] { return !holdSaveRead; });
    return directory;
}

void snowmap::Logger::Log(LogLevel, const char*, ...) {}

int main() {
    directory = fs::temp_directory_path() / ("snowmap-live-display-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    assert(fs::create_directory(directory));
    Save("level_A", 4);
    Waypoints::OnLevelChanged("level_A");
    Waypoints::RefreshNative(0);
    assert(Eventually([] { return Source("Game save (fallback)") && Shows({600}); }));

    // Start another save read, then let the live list arrive before its result.
    {
        std::lock_guard<std::mutex> lock(gate);
        saveReadStarted = false;
        holdSaveRead = true;
    }
    Waypoints::RefreshNative(0, true);
    {
        std::unique_lock<std::mutex> lock(gate);
        assert(changed.wait_for(lock, 5s, [] { return saveReadStarted; }));
    }
    live = Route{{{40, 0, 60}}, {{80, 0, -70}}};
    Waypoints::RefreshNative(0, true);
    const auto original = Waypoints::Native();
    assert(Source("Live game route") && Shows({40, 80}));
    assert(original->front().world[2] == 60 && original->back().world[2] == -70);
    {
        std::lock_guard<std::mutex> lock(gate);
        holdSaveRead = false;
    }
    changed.notify_all();

    // Normal polling observes a moved target without F8 or a new saved file.
    live->front().world[0] = 45;
    assert(Eventually([] { Waypoints::RefreshNative(0); return Shows({45, 80}); }));
    assert(original->front().world[0] == 40); // previously published snapshot stays valid
    // F8 forces an immediate read even just after a regular poll.
    live->erase(live->begin());
    const unsigned before = liveReads;
    Waypoints::RefreshNative(0, true);
    assert(liveReads == before + 1 && Shows({80}));
    Waypoints::Add(22, 3, 44);
    Waypoints::ObserveTruck(1, 75.f, -70.f);
    Waypoints::ObserveTruck(1, 80.f, -70.f);
    assert(Shows({80})); // arrivals are determined by the live source
    live = Route{};
    Waypoints::RefreshNative(0, true);
    assert(Source("Live game route") && Shows({}) && Waypoints::Count() == 1);

    // Prior saved targets cannot return, even after the grace period expires.
    live.reset();
    Waypoints::RefreshNative(0, true);
    assert(Shows({}));
    assert(Eventually([] {
        Waypoints::RefreshNative(0);
        return Source("Waiting for live route");
    }));
    assert(Shows({}));
    live = Route{{{-30, 0, 19}}};
    Waypoints::RefreshNative(0, true);
    assert(Source("Live game route") && Shows({-30}));

    Waypoints::OnLevelChanged("main_menu");
    const auto polls = liveReads;
    Waypoints::RefreshNative(0, true);
    assert(liveReads == polls && Shows({}) && Waypoints::Count() == 0);

    live.reset();
    Save("level_B", -1);
    Waypoints::OnLevelChanged("level_B");
    assert(Source("Waiting for route") && Shows({}));
    // The new level can use its own save until it sees its own live list.
    assert(Eventually([] {
        Waypoints::RefreshNative(0);
        return Source("Game save (fallback)") && Shows({-150});
    }));
    Waypoints::OnLevelChanged("");
    fs::remove(directory / "CompleteSave.cfg");
    fs::remove(directory);
}
