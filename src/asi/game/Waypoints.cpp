#include "Waypoints.h"
#include "NativeRouteSave.h"
#include "LiveRoute.h"
#include "../core/Logger.h"

#include <windows.h>
#include <chrono>
#include <mutex>

namespace snowmap::game {
namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using Route = std::vector<Waypoint>;
const auto emptyRoute = std::make_shared<const Route>();
std::mutex g_mutex;
Route g_pins;
std::string g_level;
int g_slot = -1;
std::shared_ptr<NativeRouteSave> g_reader;
NativeRouteProgress g_progress;
fs::path g_source;
bool g_readable = false;
bool g_forcePending = false;
Clock::time_point g_nextRead{};
bool g_reading = false;
Clock::time_point g_nextLiveRead{}, g_lastLiveRead{};
NativeRouteSave::Snapshot g_liveRoute;
bool g_liveSeen = false;

void PollLiveRoute(Clock::time_point now) {
    auto points = ReadLiveRoute();
    if (!points) {
        // A temporary read failure must never resurrect targets from an older autosave.
        if (g_liveRoute && now - g_lastLiveRead >= std::chrono::seconds(1)) {
            g_liveRoute.reset();
            SM_INFO("Live route %s: waiting for a consistent snapshot.", g_level.c_str());
        }
        return;
    }

    g_lastLiveRead = now;
    g_liveSeen = true;
    const auto samePosition = [](const Waypoint& a, const Waypoint& b) {
        return a.world[0] == b.world[0] && a.world[2] == b.world[2];
    };
    std::size_t changedIndex = 0;
    if (g_liveRoute) {
        while (changedIndex < points->size() && changedIndex < g_liveRoute->size() &&
               samePosition((*points)[changedIndex], (*g_liveRoute)[changedIndex])) ++changedIndex;
        if (changedIndex == points->size() && changedIndex == g_liveRoute->size()) return;
    }
    g_liveRoute = std::make_shared<const Route>(std::move(*points));
    if (changedIndex < g_liveRoute->size()) {
        const auto& target = (*g_liveRoute)[changedIndex].world;
        SM_INFO("Live route %s: %zu targets, #%zu at (%.1f, %.1f).", g_level.c_str(),
                g_liveRoute->size(), changedIndex + 1, target[0], target[2]);
    } else {
        SM_INFO("Live route %s: %zu targets.", g_level.c_str(), g_liveRoute->size());
    }
}

struct ReadJob {
    std::shared_ptr<NativeRouteSave> reader;
    std::string level;
    int slot;
    bool forced;
    HMODULE module = nullptr;
};

void CALLBACK ReadRoute(PTP_CALLBACK_INSTANCE callback, void* context) {
    std::unique_ptr<ReadJob> job(static_cast<ReadJob*>(context));
    FreeLibraryWhenCallbackReturns(callback, job->module);
    NativeRouteSave::Snapshot result = emptyRoute;
    try {
        result = job->reader->Read(SteamSaveDirectory(), job->level, job->slot);
    } catch (const std::exception&) {
        // A directory or registry entry can disappear while Steam is changing users.
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    if (job->reader == g_reader && !g_liveSeen) {
        const auto& source = job->reader->Source();
        if (source.empty()) {
            if (g_readable || job->forced)
                SM_INFO("Saved route %s: no complete matching Steam save.", job->level.c_str());
            g_readable = false;
            g_progress.BreakMotion();
        } else {
            const bool sourceChanged = source != g_source;
            if (sourceChanged) {
                g_progress = {};
                g_source = source;
            }
            const auto before = g_progress.Saved();
            const bool changed = g_progress.SetSaved(result);
            if (changed || sourceChanged || !g_readable || job->forced) {
                std::size_t first = 0;
                while (first < before->size() && first < result->size() &&
                       (*before)[first].world[0] == (*result)[first].world[0] &&
                       (*before)[first].world[2] == (*result)[first].world[2]) ++first;
                if (first < result->size())
                    SM_INFO("Saved route %s [%s]: %zu points, updated #%zu -> (%.1f, %.1f).",
                        job->level.c_str(), source.stem().string().c_str(), result->size(), first + 1,
                        (*result)[first].world[0], (*result)[first].world[2]);
                else
                    SM_INFO("Saved route %s [%s]: %zu saved, %zu remaining%s.", job->level.c_str(),
                        source.stem().string().c_str(), result->size(), g_progress.Remaining()->size(),
                        changed ? " (list shortened)" : "");
            }
            g_readable = true;
        }
    }
    g_reading = false;
}
}

void Waypoints::Add(float x, float y, float z) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_pins.push_back({{x, y, z}});
}

void Waypoints::Clear() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_pins.clear();
}

void Waypoints::OnLevelChanged(const std::string& level) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_pins.clear();
    g_level = level;
    g_liveRoute.reset();
    g_liveSeen = false;
    g_nextLiveRead = {};
    g_forcePending = false;
    g_progress = {};
    g_source.clear();
    g_readable = false;
    g_nextRead = {};
    g_reader = (level.empty() || level.find("main_menu") != std::string::npos)
        ? nullptr : std::make_shared<NativeRouteSave>(fs::file_time_type::clock::now());
}

void Waypoints::RefreshNative(int slot, bool force) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_reader) return;
    const auto now = Clock::now();
    if (force || now >= g_nextLiveRead) {
        g_nextLiveRead = now + std::chrono::milliseconds(100);
        PollLiveRoute(now);
    }
    if (g_liveSeen) return;
    if (slot != g_slot) {
        g_slot = slot;
        g_reader = std::make_shared<NativeRouteSave>(fs::file_time_type::clock::now());
        g_progress = {};
        g_source.clear();
        g_readable = false;
        g_nextRead = {};
    }
    g_forcePending = g_forcePending || force;
    if (g_reading || (!g_forcePending && now < g_nextRead)) return;
    g_nextRead = now + std::chrono::seconds(1);
    auto job = std::make_unique<ReadJob>(ReadJob{g_reader, g_level, slot, g_forcePending});
    g_forcePending = false;
    // A worker may still be parsing when a loader unloads the ASI.
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(&ReadRoute), &job->module)) return;
    if (TrySubmitThreadpoolCallback(ReadRoute, job.get(), nullptr)) {
        job.release();
        g_reading = true;
    } else {
        FreeLibrary(job->module);
    }
}

void Waypoints::ObserveTruck(std::uintptr_t identity, float x, float z) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_liveSeen && g_readable && g_progress.Observe(identity, x, z, Clock::now()))
        SM_INFO("Saved route %s: reached next point, %zu remaining.", g_level.c_str(), g_progress.Remaining()->size());
}

NativeRouteSave::Snapshot Waypoints::Native() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_liveSeen) return g_liveRoute ? g_liveRoute : emptyRoute;
    return g_readable ? g_progress.Remaining() : emptyRoute;
}

const char* Waypoints::NativeSource() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_liveRoute) return "Live game route";
    if (g_liveSeen) return "Waiting for live route";
    return g_readable ? "Game save (fallback)" : "Waiting for route";
}

std::vector<Waypoint> Waypoints::All() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_pins;
}

size_t Waypoints::Count() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_pins.size();
}

} // namespace snowmap::game
