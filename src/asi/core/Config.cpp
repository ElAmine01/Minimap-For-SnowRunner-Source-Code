#include "Config.h"
#include "Logger.h"

#include <windows.h>
#include <shlwapi.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <vector>
#include <fstream>
#include <nlohmann/json.hpp>

namespace snowmap {

using nlohmann::json;
using nlohmann::ordered_json;

namespace {

std::mutex g_fileMutex;
const ordered_json kEmptyOptions = ordered_json::object();
ordered_json g_lastValues;
std::string g_lastPath;

// Edits and retries run on the render thread, including when F7 is closed.
bool g_unsaved = false;
std::chrono::steady_clock::time_point g_nextAttempt{};

struct SettingsWriteLock {
    HANDLE mutex = CreateMutexW(nullptr, FALSE, LR"(Local\SnowMap.Options.Write)");
    bool acquired = false;
    SettingsWriteLock() {
        if (!mutex) return;
        const DWORD wait = WaitForSingleObject(mutex, 250);
        acquired = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
    }
    ~SettingsWriteLock() {
        if (acquired) ReleaseMutex(mutex);
        if (mutex) CloseHandle(mutex);
    }
};

ordered_json EncodeOptions(const Config& cfg) {
    ordered_json j;

    j["_comment"]     = "SnowMap options. Reload key rereads this file; changes in the overlay are saved automatically.";
    j["_anchor_help"] = "0 = TopLeft, 1 = TopRight, 2 = BottomLeft, 3 = BottomRight";
    j["anchor"]       = static_cast<int>(cfg.anchor);
    j["position_x"]   = cfg.position_x;
    j["position_y"]   = cfg.position_y;
    j["size_px"]      = cfg.size_px;

    j["zoom"]               = cfg.zoom;
    j["opacity"]            = cfg.opacity;
    j["rotate_with_player"] = cfg.rotate_with_player;
    j["show_player_arrow"]  = cfg.show_player_arrow;
    j["minimap_visible"]    = cfg.minimap_visible;

    j["_key_help"]    = "Windows virtual-key codes in decimal. F5=116 F6=117 F7=118 F8=119 Plus=187 Minus=189";
    j["toggle_key"]   = cfg.toggle_key;
    j["reload_key"]   = cfg.reload_key;
    j["debug_key"]    = cfg.debug_key;
    j["waypoint_key"] = cfg.waypoint_key;
    j["zoom_in_key"]  = cfg.zoom_in_key;
    j["zoom_out_key"] = cfg.zoom_out_key;

    j["_pad_help"]         = "XINPUT_GAMEPAD_* bitmask, 0 disables. A=4096 B=8192 X=16384 Y=32768 LB=256 RB=512";
    j["pad_toggle_btn"]    = cfg.pad_toggle_btn;
    j["pad_reload_btn"]    = cfg.pad_reload_btn;
    j["pad_zoom_in_btn"]   = cfg.pad_zoom_in_btn;
    j["pad_zoom_out_btn"]  = cfg.pad_zoom_out_btn;
    j["pad_waypoint_btn"]  = cfg.pad_waypoint_btn;

    j["blips_png_path"]     = cfg.blips_png_path;
    j["_blip_help"]         = "blips.png is a grid of square cells, left to right. Shipped sheet: "
                              "0 arrow, 1 fuel, 2 truck, 3 trailer, 4 waypoint, 5 cargo.";
    j["show_blips"]         = cfg.show_blips;
    j["blip_size_px"]       = cfg.blip_size_px;
    j["player_marker_px"]   = cfg.player_marker_px;
    j["blip_atlas_cell_px"] = cfg.blip_atlas_cell_px;
    j["blip_atlas_columns"] = cfg.blip_atlas_columns;
    j["blip_rotate_icons"]  = cfg.blip_rotate_icons;
    j["blip_max_distance"]  = cfg.blip_max_distance;

    j["blip_icon_player"]    = cfg.blip_icon_player;
    j["blip_icon_waypoint"]  = cfg.blip_icon_waypoint;
    j["blip_show_waypoints"] = cfg.blip_show_waypoints;

    j["show_game_route"] = cfg.show_game_route;
    j["game_route_slot"] = cfg.game_route_slot;
    for (const auto& icon : kMapIcons)
        j["map_icons"][icon.key] = cfg.map_icons[static_cast<std::size_t>(icon.kind)];

    j["max_capture_size_px"] = cfg.max_capture_size_px;
    j["draw_debug_window"]   = cfg.draw_debug_window;

    return j;
}

// Preserve fields written by other instances or edited in options.json while the game runs.
void MergeChanges(ordered_json& output, const ordered_json& current, const ordered_json& previous) {
    for (const auto& [key, value] : current.items()) {
        const auto old = previous.find(key);
        if (value.is_object() && output.contains(key) && output[key].is_object()) {
            MergeChanges(output[key], value, old != previous.end() && old->is_object() ? *old : kEmptyOptions);
        } else if (!output.contains(key) || old == previous.end() || *old != value) {
            output[key] = value;
        }
    }
}

bool WriteAtomically(const std::filesystem::path& target, const std::string& bytes) {
    wchar_t temporary[MAX_PATH];
    if (!GetTempFileNameW(target.parent_path().c_str(), L"smo", 0, temporary)) return false;
    HANDLE file = CreateFileW(temporary, GENERIC_WRITE, 0, nullptr, TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    bool ok = false;
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)
             && written == bytes.size() && FlushFileBuffers(file);
        if (!CloseHandle(file)) ok = false;
    }
    if (ok && MoveFileExW(temporary, target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    const auto error = GetLastError();
    DeleteFileW(temporary);
    SetLastError(error);
    return false;
}


// Utility: json.value() with a log line when a field is missing — lets us
// spot typos in options.json without crashing the mod.
template <typename T>
T GetField(const json& j, const char* key, T fallback)
{
    auto it = j.find(key);
    if (it == j.end()) return fallback;
    try { return it->get<T>(); }
    catch (const std::exception& e) {
        SM_WARN("options.json: field '%s' has wrong type (%s), using default.",
                key, e.what());
        return fallback;
    }
}

} // namespace

MapPlacement Config::Placement(int width, int height) const {
    MapPlacement p{};
    p.max_size = std::max(1, std::min(width, height));
    p.size = std::clamp(size_px, std::min(64, p.max_size), p.max_size);
    p.max_x = std::max(0, width - p.size);
    p.max_y = std::max(0, height - p.size);
    p.inset_x = std::clamp(position_x, 0, p.max_x);
    p.inset_y = std::clamp(position_y, 0, p.max_y);
    p.x = (anchor == TopRight || anchor == BottomRight) ? p.max_x - p.inset_x : p.inset_x;
    p.y = (anchor == BottomLeft || anchor == BottomRight) ? p.max_y - p.inset_y : p.inset_y;
    return p;
}

bool Config::ResolveDefaultPath(char* out, size_t cap)
{
    char exePath[MAX_PATH];
    if (!GetModuleFileNameA(nullptr, exePath, MAX_PATH)) return false;
    PathRemoveFileSpecA(exePath);
    return _snprintf_s(out, cap, _TRUNCATE,
                       "%s\\SnowMap\\options.json", exePath) > 0;
}

bool Config::LoadFromFile(const char* path)
{
    std::lock_guard<std::mutex> localLock(g_fileMutex);
    std::ifstream in(path);
    if (!in.is_open()) {
        SM_WARN("Config: cannot open '%s' — keeping defaults.", path);
        return false;
    }

    json j;
    try {
        in >> j;
    } catch (const std::exception& e) {
        SM_ERROR("Config: JSON parse error in '%s': %s", path, e.what());
        return false;
    }

    position_x          = GetField(j, "position_x",          position_x);
    position_y          = GetField(j, "position_y",          position_y);
    size_px             = GetField(j, "size_px",             size_px);
    anchor              = static_cast<Anchor>(GetField<int>(j, "anchor", anchor));
    zoom                = GetField(j, "zoom",                zoom);
    opacity             = GetField(j, "opacity",             opacity);
    rotate_with_player  = GetField(j, "rotate_with_player",  rotate_with_player);
    show_player_arrow   = GetField(j, "show_player_arrow",   show_player_arrow);
    minimap_visible     = GetField(j, "minimap_visible",     minimap_visible);
    toggle_key          = GetField(j, "toggle_key",          toggle_key);
    reload_key          = GetField(j, "reload_key",          reload_key);
    debug_key           = GetField(j, "debug_key",           debug_key);
    waypoint_key        = GetField(j, "waypoint_key",        waypoint_key);
    zoom_in_key         = GetField(j, "zoom_in_key",         zoom_in_key);
    zoom_out_key        = GetField(j, "zoom_out_key",        zoom_out_key);
    pad_toggle_btn      = static_cast<uint16_t>(GetField<int>(j, "pad_toggle_btn",   static_cast<int>(pad_toggle_btn)));
    pad_reload_btn      = static_cast<uint16_t>(GetField<int>(j, "pad_reload_btn",   static_cast<int>(pad_reload_btn)));
    pad_zoom_in_btn     = static_cast<uint16_t>(GetField<int>(j, "pad_zoom_in_btn",  static_cast<int>(pad_zoom_in_btn)));
    pad_zoom_out_btn    = static_cast<uint16_t>(GetField<int>(j, "pad_zoom_out_btn", static_cast<int>(pad_zoom_out_btn)));
    pad_waypoint_btn    = static_cast<uint16_t>(GetField<int>(j, "pad_waypoint_btn", static_cast<int>(pad_waypoint_btn)));
    blips_png_path      = GetField<std::string>(j, "blips_png_path",   blips_png_path);

    show_blips          = GetField(j, "show_blips",           show_blips);
    blip_size_px        = GetField(j, "blip_size_px",         blip_size_px);
    player_marker_px    = GetField(j, "player_marker_px",     player_marker_px);
    blip_atlas_cell_px  = GetField(j, "blip_atlas_cell_px",   blip_atlas_cell_px);
    blip_atlas_columns  = GetField(j, "blip_atlas_columns",   blip_atlas_columns);
    blip_rotate_icons   = GetField(j, "blip_rotate_icons",    blip_rotate_icons);
    blip_max_distance   = GetField(j, "blip_max_distance",    blip_max_distance);

    blip_icon_player    = GetField(j, "blip_icon_player",     blip_icon_player);
    blip_icon_waypoint  = GetField(j, "blip_icon_waypoint",   blip_icon_waypoint);
    blip_show_waypoints = GetField(j, "blip_show_waypoints",  blip_show_waypoints);

    show_game_route = GetField(j, "show_game_route", show_game_route);
    const int routeSlot = GetField(j, "game_route_slot", game_route_slot);
    game_route_slot = routeSlot >= 0 && routeSlot <= 3 ? routeSlot : -1;
    const auto icons = j.find("map_icons");
    if (icons != j.end() && icons->is_object()) {
        for (const auto& icon : kMapIcons) {
            auto& enabled = map_icons[static_cast<std::size_t>(icon.kind)];
            enabled = GetField(*icons, icon.key, enabled);
        }
    }

    max_capture_size_px = GetField(j, "max_capture_size_px", max_capture_size_px);
    draw_debug_window   = GetField(j, "draw_debug_window",   draw_debug_window);

    // Clamp here rather than at the key handler so a hand-edited options.json
    // cannot start the mod outside the stepped zoom range.
    zoom = std::clamp(zoom, kZoomMin, kZoomMax);

    if (this == &GetConfig()) {
        g_lastPath = path;
        g_lastValues = EncodeOptions(*this);
    }
    SM_INFO("Config loaded from '%s'.", path);
    return true;
}

bool Config::SaveToFile(const char* path) const
{
    std::lock_guard<std::mutex> localLock(g_fileMutex);
    // A second SnowRunner instance may edit another setting in the same file.
    SettingsWriteLock writer;
    if (!writer.acquired) return false;

    std::error_code ec;
    const auto target = std::filesystem::absolute(path, ec);
    if (ec) return false;
    std::filesystem::create_directories(target.parent_path(), ec);
    if (ec) return false;

    ordered_json output = ordered_json::object();
    if (std::filesystem::exists(target, ec)) {
        std::ifstream input(target);
        if (!input) return false;
        output = ordered_json::parse(input, nullptr, false);
        if (!output.is_object()) {
            SM_WARN("Config: '%s' contains invalid JSON; keeping the existing file.", path);
            return false;
        }
    } else if (ec) {
        return false;
    }

    const auto current = EncodeOptions(*this);
    const bool trackChanges = this == &GetConfig();
    const auto& baseline = trackChanges && g_lastPath == path ? g_lastValues : kEmptyOptions;
    MergeChanges(output, current, baseline);
    if (!WriteAtomically(target, output.dump(2) + '\n')) {
        SM_WARN("Config: could not replace '%s' (Windows error %lu).", path, GetLastError());
        return false;
    }
    if (trackChanges) {
        g_lastValues = current;
        g_lastPath = path;
    }
    SM_INFO("Config saved to '%s'.", path);
    return true;
}

void RetryUnsavedOptions() {
    using Clock = std::chrono::steady_clock;
    if (!g_unsaved || Clock::now() < g_nextAttempt) return;
    char path[MAX_PATH];
    if (Config::ResolveDefaultPath(path, MAX_PATH) && GetConfig().SaveToFile(path)) {
        g_unsaved = false;
        g_nextAttempt = {};
    } else {
        g_nextAttempt = Clock::now() + std::chrono::seconds(1);
    }
}

void SaveUserOptions() {
    g_unsaved = true;
    RetryUnsavedOptions();
}

bool HasUnsavedOptions() { return g_unsaved; }

Config& GetConfig()
{
    static Config cfg;
    return cfg;
}

} // namespace snowmap
