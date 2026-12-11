#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "MinimapRenderer.h"
#include "MapBackground.h"
#include "BlipAtlas.h"
#include "GameMapIcons.h"
#include "DebugOverlay.h"
#include "TextureLoader.h"
#include "MapDownloader.h"
#include "../core/Config.h"
#include "../core/Globals.h"
#include "../core/Logger.h"
#include "../game/MemoryScan.h"
#include "../game/OffsetScanner.h"
#include "../game/PlayerState.h"
#include "../game/Waypoints.h"
#include "../game/MapLocations.h"
#include "../hooks/D3D11Hook.h"

#include <windows.h>
#include <Xinput.h>
#include <shlobj.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <filesystem>
#include <future>
#include <chrono>
#include <mutex>
#include <atomic>

namespace snowmap::render {
namespace {

LoadedTexture             g_satelliteTexture;
ID3D11ShaderResourceView* g_capturedSRV = nullptr;

using Microsoft::WRL::ComPtr;
enum class CachePhase { CheckDisk, Download, Decode, Ready, Failed };
CachePhase g_cachePhase = CachePhase::CheckDisk;
std::filesystem::path g_imagePath;
std::shared_ptr<MapDownloader> g_download;
std::future<LoadedTexture> g_loadFuture;
bool g_discardLoad = false;
ComPtr<ID3D11ShaderResourceView> g_ignoredCapture;

void ResetCloudCache() {
    g_download.reset();
    g_discardLoad = g_loadFuture.valid();
    g_satelliteTexture.Release();
    G().minimapTextureLoaded.store(false, std::memory_order_release);
    g_cachePhase = CachePhase::CheckDisk;
}

void DiscardCapture() {
    if (g_capturedSRV) { g_capturedSRV->Release(); g_capturedSRV = nullptr; }
    g_ignoredCapture.Attach(hooks::AcquireMinimapSRV());
}

static LoadedTexture      g_blipsTexture;
static bool               g_blipsLoadAttempted = false;

static std::mutex         g_detectionMutex;
static std::string        g_pendingLevelId;

// +90 deg to align engine heading with map UV north.
constexpr float kOffset90 = 1.57079632679f;

using game::scan::SafeRead;

// The capture hook can create a second SRV for the texture uploaded by WIC.
void IgnoreUploadCapture(const LoadedTexture& texture) {
    ComPtr<ID3D11ShaderResourceView> captured;
    captured.Attach(hooks::AcquireMinimapSRV());
    if (!captured || !texture.Valid()) return;
    ComPtr<ID3D11Resource> capturedResource, uploadedResource;
    captured->GetResource(capturedResource.GetAddressOf());
    texture.srv->GetResource(uploadedResource.GetAddressOf());
    if (capturedResource.Get() == uploadedResource.Get()) g_ignoredCapture = captured;
}

void CollectDecodedMap() {
    if (!g_loadFuture.valid() ||
        g_loadFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    LoadedTexture result;
    try {
        result = g_loadFuture.get();
    } catch (const std::exception& e) {
        SM_ERROR("Map texture load failed: %s", e.what());
    }
    if (g_discardLoad && !result.Valid()) {
        // A failed WIC upload may already have reached the capture hook.
        g_ignoredCapture.Attach(hooks::AcquireMinimapSRV());
    } else {
        IgnoreUploadCapture(result);
    }
    if (g_discardLoad) {
        result.Release();
    } else if (result.Valid()) {
        g_satelliteTexture = result;
        g_cachePhase = CachePhase::Ready;
        G().minimapTextureLoaded.store(true, std::memory_order_release);
    } else {
        // Replace an unreadable old cache entry once. A failed replacement is final for this visit.
        g_cachePhase = g_download ? CachePhase::Failed : CachePhase::Download;
    }
}

void ProcessCloudCache() {
    CollectDecodedMap();
    if (g_cachePhase == CachePhase::Ready || g_cachePhase == CachePhase::Failed) return;

    if (g_cachePhase == CachePhase::CheckDisk) {
        wchar_t exe[MAX_PATH];
        const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (!length || length >= MAX_PATH) { g_cachePhase = CachePhase::Failed; return; }
        std::string levelId;
        {
            std::lock_guard<std::mutex> lk(g_detectionMutex);
            levelId = g_pendingLevelId;
        }
        if (levelId.empty() || levelId.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos) {
            g_cachePhase = CachePhase::Failed;
            return;
        }
        const auto cache = std::filesystem::path(exe).parent_path() / L"SnowMap" / L"cache";
        std::error_code error;
        std::filesystem::create_directories(cache, error);
        if (error) { g_cachePhase = CachePhase::Failed; return; }
        g_imagePath = cache / (levelId + ".png");
        g_cachePhase = MapDownloader::IsCompletePng(g_imagePath) ? CachePhase::Decode : CachePhase::Download;
    }
    if (g_cachePhase == CachePhase::Download) {
        if (!g_download) g_download = MapDownloader::Start(g_imagePath.stem().string(), g_imagePath);
        const auto status = g_download->GetStatus();
        if (status == MapDownloader::Status::Downloading) return;
        if (status == MapDownloader::Status::Failed) { g_cachePhase = CachePhase::Failed; return; }
        g_cachePhase = CachePhase::Decode;
    }
    if (g_loadFuture.valid() || !G().device) return;
    g_discardLoad = false;
    ComPtr<ID3D11Device> device = G().device;
    try {
        g_loadFuture = std::async(std::launch::async, [device, path = g_imagePath.u8string()] {
            return LoadImageFromDisk(device.Get(), path, true);
        });
    } catch (const std::exception& e) {
        SM_ERROR("Could not start map texture load: %s", e.what());
        g_cachePhase = CachePhase::Failed;
    }
}

void RefreshCapture() {
    // Until the loader returns, its GPU upload and the game's own capture are indistinguishable.
    if (g_loadFuture.valid()) return;
    ComPtr<ID3D11ShaderResourceView> fresh;
    fresh.Attach(hooks::AcquireMinimapSRV());
    if (!fresh || fresh.Get() == g_ignoredCapture.Get() || fresh.Get() == g_capturedSRV) return;
    if (g_capturedSRV) g_capturedSRV->Release();
    g_capturedSRV = fresh.Detach();
    g_ignoredCapture.Reset();
}

void TryLoadBlips() {
    if (g_blipsTexture.Valid() || g_blipsLoadAttempted) return;
    g_blipsLoadAttempted = true;
    char exe[MAX_PATH];
    if (!GetModuleFileNameA(nullptr, exe, MAX_PATH)) return;
    char* slash = strrchr(exe, '\\');
    if (slash) *slash = '\0';
    const auto& cfg = GetConfig();
    // Unflipped: the atlas is a sprite sheet, not the north-up satellite map.
    g_blipsTexture = LoadImageFromDisk(G().device, std::string(exe) + "\\" + cfg.blips_png_path, false);
    if (g_blipsTexture.Valid()) {
        SM_INFO("Blips atlas loaded (%d x %d), %d px cells x %d columns.",
                g_blipsTexture.width, g_blipsTexture.height,
                cfg.blip_atlas_cell_px, cfg.blip_atlas_columns);
    } else {
        SM_WARN("Blips atlas '%s' could not be loaded.", cfg.blips_png_path.c_str());
    }
}

static char s_ramLevelId[64] = {};

static bool ReadLevelId(uintptr_t session, char* out, size_t cap) {
    uint32_t length = 0;
    if (!SafeRead(session + game::layout::kSessionNameLength, &length, sizeof(length))) return false;
    if (length < 6 || static_cast<size_t>(length) + 1 > cap) return false;

    // Short ids live in the object's inline buffer; anything longer than the
    // buffer would spill to heap storage the same slot then points at.
    if (length <= game::layout::kMaxInlineNameLength) {
        if (!SafeRead(session + game::layout::kSessionName, out, length + 1)) return false;
    } else {
        uintptr_t heap = 0;
        if (!SafeRead(session + game::layout::kSessionName, &heap, sizeof(heap)) || !heap) return false;
        if (!SafeRead(heap, out, length + 1)) return false;
    }

    out[cap - 1] = '\0';
    return out[length] == '\0' && strncmp(out, "level_", 6) == 0;
}

static bool PollLevelIdFromRam() {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point nextPoll{};
    static bool drivingLevel = false;
    const auto now = Clock::now();
    if (now < nextPoll) return drivingLevel;
    nextPoll = now + std::chrono::milliseconds(500);
    drivingLevel = false;

    const uintptr_t global = game::OffsetScanner::SessionGlobal();
    if (!global) return false;

    uintptr_t session = 0;
    if (!SafeRead(global, &session, sizeof(session)) || !session) {
        game::OffsetScanner::ReportSessionResult(false);
        return false;
    }

    char levelId[64] = {};
    if (!ReadLevelId(session, levelId, sizeof(levelId))) {
        game::OffsetScanner::ReportSessionResult(false);
        return false;
    }
    game::OffsetScanner::ReportSessionResult(true);

    if (strcmp(levelId, s_ramLevelId) != 0) {
        memcpy(s_ramLevelId, levelId, sizeof(s_ramLevelId));
        MinimapRenderer::OnLevelDetected(std::string(levelId));
    }
    drivingLevel = strstr(levelId, "main_menu") == nullptr;
    return drivingLevel;
}

static bool PollVehicleFromRam() {
    const uintptr_t global = game::OffsetScanner::TruckControlGlobal();
    if (!global) return false;

    // Chain: TruckControl -> [+0x08] -> tsn -> [+0x60] -> mid -> [+0x68] -> chassis_body
    uintptr_t truck_control = 0;
    if (!SafeRead(global, &truck_control, sizeof(truck_control)) || !truck_control) return false;

    uintptr_t tsn = 0;
    if (!SafeRead(truck_control + game::layout::kTruckSimNode, &tsn, sizeof(tsn)) || !tsn) return false;

    uintptr_t mid = 0;
    if (!SafeRead(tsn + game::layout::kSimNodeChild, &mid, sizeof(mid)) || !mid) return false;

    uintptr_t chassis = 0;
    if (!SafeRead(mid + game::layout::kChildChassisBody, &chassis, sizeof(chassis)) || !chassis) return false;

    // State C is a single transform. Read its basis and position together.
    constexpr auto stateOffset = game::layout::kBodyWorldPosition - offsetof(game::ChassisTransform, position);
    static_assert(stateOffset + offsetof(game::ChassisTransform, left) == game::layout::kBodyRightVector);
    game::ChassisTransform pose;
    if (!SafeRead(chassis + stateOffset, &pose, sizeof(pose)) || !game::PlayerState::UpdateFromChassis(pose))
        return false;
    game::Waypoints::ObserveTruck(chassis, pose.position[0], pose.position[2]);
    return true;
}

// Sample the truck independently of monitor refresh rate. Reuse the last
// sample between polls; a failed sample immediately withdraws the marker.
static void UpdateTracking(bool drivingLevel) {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point nextSample{};
    static bool wasValid = false;
    const auto now = Clock::now();
    if (drivingLevel && now < nextSample) return;
    if (!drivingLevel && !wasValid && nextSample == Clock::time_point{}) return;
    nextSample = drivingLevel ? now + std::chrono::milliseconds(33) : Clock::time_point{};
    const bool valid = drivingLevel && PollVehicleFromRam();
    game::OffsetScanner::ReportTruckResult(valid, drivingLevel);
    if (!valid) {
        game::PlayerState::Clear();
        game::Waypoints::ObserveTruck(0, 0.f, 0.f);
    }
    if (valid != wasValid) {
        SM_INFO("Live truck position %s.", valid ? "available" : "unavailable");
        wasValid = valid;
    }
}

void ReloadConfigFromDisk() {
    char path[MAX_PATH];
    if (Config::ResolveDefaultPath(path, MAX_PATH)) GetConfig().LoadFromFile(path);
}

static void PollInput(bool drivingLevel) {
    using clock = std::chrono::steady_clock;
    using ms    = std::chrono::milliseconds;
    Config& cfg = GetConfig();

    static bool              s_toggleDown   = false;
    static bool              s_reloadDown   = false;
    static bool              s_debugDown    = false;
    static bool              s_waypointDown = false;
    static clock::time_point s_lastToggle{};
    static clock::time_point s_lastReload{};
    static clock::time_point s_lastDebug{};
    static clock::time_point s_lastWaypoint{};
    static clock::time_point s_lastZoomIn{};
    static clock::time_point s_lastZoomOut{};

    const auto now  = clock::now();
    XINPUT_STATE state{};
    const bool padConnected = (XInputGetState(0, &state) == ERROR_SUCCESS);

    auto isActionDown = [&](int vk, uint16_t padBtn) {
        const bool keyDown = (GetAsyncKeyState(vk & 0xFF) & 0x8000) != 0;
        const bool padDown = padConnected && padBtn != 0 && (state.Gamepad.wButtons & padBtn) != 0;
        return keyDown || padDown;
    };

    auto debouncedPress = [&](int vk, uint16_t padBtn, bool& wasDown, clock::time_point& last) {
        const bool down = isActionDown(vk, padBtn);
        bool fired = false;
        if (down && !wasDown && now - last > ms(200)) {
            fired = true; last = now;
        }
        wasDown = down;
        return fired;
    };

    auto debouncedHold = [&](int vk, uint16_t padBtn, clock::time_point& last) {
        if (isActionDown(vk, padBtn) && now - last > ms(200)) {
            last = now; return true;
        }
        return false;
    };

    bool changed = false;
    if (debouncedPress(cfg.toggle_key, cfg.pad_toggle_btn, s_toggleDown, s_lastToggle)) {
        cfg.minimap_visible = !cfg.minimap_visible;
        changed = true;
    }

    if (debouncedPress(cfg.reload_key, cfg.pad_reload_btn, s_reloadDown, s_lastReload))
        ReloadConfigFromDisk();

    if (debouncedPress(cfg.debug_key, 0, s_debugDown, s_lastDebug))
        DebugOverlay::Toggle();

    if (debouncedPress(cfg.waypoint_key, cfg.pad_waypoint_btn, s_waypointDown, s_lastWaypoint)) {
        const bool pinButton = padConnected && cfg.pad_waypoint_btn &&
                               (state.Gamepad.wButtons & cfg.pad_waypoint_btn) != 0;
        if (pinButton || (GetAsyncKeyState(VK_SHIFT) & 0x8000)) {
            const auto truck = game::PlayerState::Current();
            if (truck.valid) {
                game::Waypoints::Add(truck.eye_world[0], truck.eye_world[1], truck.eye_world[2]);
                SM_INFO("Manual pin placed at %.1f / %.1f.", truck.eye_world[0], truck.eye_world[2]);
            }
        } else if (drivingLevel) {
            game::Waypoints::RefreshNative(cfg.game_route_slot, true);
            SM_INFO("Manual game route refresh requested.");
        }
    }

    const float previousZoom = cfg.zoom;
    if (debouncedHold(cfg.zoom_in_key, cfg.pad_zoom_in_btn, s_lastZoomIn))
        cfg.zoom = std::min(cfg.zoom + Config::kZoomStep, Config::kZoomMax);

    if (debouncedHold(cfg.zoom_out_key, cfg.pad_zoom_out_btn, s_lastZoomOut))
        cfg.zoom = std::max(cfg.zoom - Config::kZoomStep, Config::kZoomMin);

    G().overlayVisible.store(cfg.minimap_visible, std::memory_order_release);
    if (changed || cfg.zoom != previousZoom) SaveUserOptions();
}

// ---------------------------------------------------------------------------
//  Blips
// ---------------------------------------------------------------------------

/// Icon rotation for an entity.
///
/// Screen up is world +Z and screen right is +X, so a truck facing heading h
/// points along (cos h, -sin h) in screen space. An atlas icon drawn pointing up
/// therefore needs a screen rotation of pi/2 - h, and DrawBlipIcon rotates by
/// -a, giving a = h - pi/2. When the map rotates with the player, every angle is
/// relative to the player's own heading instead.
float BlipAngle(float entity_heading, float player_heading, bool rotate_with_player)
{
    return rotate_with_player ? (entity_heading - player_heading)
                              : (entity_heading - kOffset90);
}

void DrawBlipIcon(ImDrawList* dl, ImVec2 at, float size, float angle, BlipKind kind)
{
    const Config& cfg  = GetConfig();
    const float   half = size * 0.5f;

    const float ca = cosf(angle);
    const float sa = -sinf(angle);
    auto corner = [&](float dx, float dy) -> ImVec2 {
        return ImVec2(at.x + dx * ca - dy * sa, at.y + dx * sa + dy * ca);
    };

    if (g_blipsTexture.Valid()) {
        const int    cell = BlipCellForKind(kind);
        const BlipUv uv   = BlipCellUv(cell, g_blipsTexture.width, g_blipsTexture.height,
                                       cfg.blip_atlas_cell_px, cfg.blip_atlas_columns);

        // One line per kind, so a sheet that samples wrong is diagnosable from
        // the log instead of by squinting at a 30px quad.
        static bool s_logged[static_cast<int>(BlipKind::Count)] = {};
        const int   slot = static_cast<int>(kind);
        if (slot >= 0 && slot < static_cast<int>(BlipKind::Count) && !s_logged[slot]) {
            s_logged[slot] = true;
            SM_INFO("Blip %s -> cell %d, uv (%.4f, %.4f)-(%.4f, %.4f).",
                    BlipKindName(kind), cell, uv.u0, uv.v0, uv.u1, uv.v1);
        }

        dl->AddImageQuad(reinterpret_cast<ImTextureID>(g_blipsTexture.srv),
                         corner(-half, -half), corner(half, -half),
                         corner(half, half),   corner(-half, half),
                         ImVec2(uv.u0, uv.v0), ImVec2(uv.u1, uv.v0),
                         ImVec2(uv.u1, uv.v1), ImVec2(uv.u0, uv.v1),
                         IM_COL32_WHITE);
        return;
    }

    dl->AddCircleFilled(at, half * 0.6f, BlipKindColor(kind));
    dl->AddCircle(at, half * 0.6f, IM_COL32(20, 20, 20, 220), 0, 1.5f);
}

bool MarkerInView(const ImVec2& at, const ImVec2& min, const ImVec2& max, float margin) {
    return at.x >= min.x - margin && at.x <= max.x + margin &&
           at.y >= min.y - margin && at.y <= max.y + margin;
}

bool WithinMarkerRange(float dx, float dz) {
    const float limit = GetConfig().blip_max_distance;
    return limit <= 0.f || dx * dx + dz * dz <= limit * limit;
}

void DrawGameIcon(ImDrawList* dl, ImVec2 at, float size, const GameIconRegion& icon) {
    const float width = size * std::min(1.f, icon.aspect);
    const float height = size / std::max(1.f, icon.aspect);
    dl->AddImage(reinterpret_cast<ImTextureID>(icon.texture),
                 ImVec2(at.x - width * .5f, at.y - height * .5f),
                 ImVec2(at.x + width * .5f, at.y + height * .5f),
                 ImVec2(icon.u0, icon.v0), ImVec2(icon.u1, icon.v1));
}

void DrawRouteNumber(ImDrawList* dl, ImVec2 at, float radius, ImU32 color, const char* text) {
    dl->AddCircleFilled(at, radius + 1.f, IM_COL32(15, 20, 23, 235));
    dl->AddCircleFilled(at, radius, color);
    ImFont* font = ImGui::GetFont();
    const float fontSize = radius * 1.6f;
    const auto extent = font->CalcTextSizeA(fontSize, 1000.f, 0.f, text);
    dl->AddText(font, fontSize, ImVec2(at.x - extent.x * .5f, at.y - extent.y * .5f),
                IM_COL32_WHITE, text);
}

int DrawMapMarkers(ImDrawList* dl, const Projection& proj, const game::PlayerSnapshot& snap,
                   const ImVec2& wMin, const ImVec2& wMax, DebugInfo& debug) {
    const auto& cfg = GetConfig();
    if (!proj.world_ok || !cfg.show_blips) return 0;
    const float size = static_cast<float>(std::clamp(cfg.blip_size_px, 8, 96));
    const auto locations = MapLocations::ForLevel(debug.level_id);
    debug.location_count = locations->size();
    int drawn = 0;
    for (const auto& loc : *locations) {
        const auto i = static_cast<std::size_t>(loc.kind);
        if (i >= kMapIcons.size() || !cfg.map_icons[i]) continue;
        const float dx = loc.x - snap.eye_world[0], dz = loc.z - snap.eye_world[2];
        if (!WithinMarkerRange(dx, dz)) continue;
        const auto at = proj.Project(dx, dz);
        if (!MarkerInView(at, wMin, wMax, size * .5f)) continue;
        GameIconRegion icon{};
        if (!GameMapIcons::Lookup(G().device, loc.iconId, icon) &&
            !GameMapIcons::Lookup(G().device, kMapIcons[i].preview_id, icon)) continue;
        DrawGameIcon(dl, at, size, icon);
        ++drawn;
    }

    if (cfg.show_game_route) {
        const auto route = game::Waypoints::Native();
        // Keep the order of the points placed on the game's own map.
        ImVec2 previous = proj.center;
        for (std::size_t i = 0; i < route->size(); ++i) {
            const auto& wp = (*route)[i];
            const float dx = wp.world[0] - snap.eye_world[0], dz = wp.world[2] - snap.eye_world[2];
            const auto at = proj.Project(dx, dz);
            dl->AddLine(previous, at, IM_COL32(57, 204, 237, 215), 2.f);
            previous = at;
        }
        for (std::size_t i = 0; i < route->size(); ++i) {
            const auto& wp = (*route)[i];
            const float dx = wp.world[0] - snap.eye_world[0], dz = wp.world[2] - snap.eye_world[2];
            const auto at = proj.Project(dx, dz);
            if (!WithinMarkerRange(dx, dz) || !MarkerInView(at, wMin, wMax, size * .35f)) continue;
            const bool finalTarget = i + 1 == route->size();
            const char* symbol = finalTarget ? "minimap_gps_point" : (i == 0 ? "gps_mid_next" : "gps_mid");
            GameIconRegion icon{};
            if (GameMapIcons::Lookup(G().device, symbol, icon) ||
                (!finalTarget && GameMapIcons::Lookup(G().device, "markerGpsImg", icon))) {
                DrawGameIcon(dl, at, size, icon);
                if (i == 0) {
                    const auto meters = std::lround(std::hypot(dx, dz));
                    const auto distance = std::to_string(meters) + " m";
                    const auto extent = ImGui::CalcTextSize(distance.c_str());
                    const ImVec2 pos(at.x - extent.x * .5f, at.y - size * .5f - extent.y);
                    dl->AddText(ImVec2(pos.x + 1.f, pos.y + 1.f), IM_COL32(0, 0, 0, 230), distance.c_str());
                    dl->AddText(pos, IM_COL32(57, 204, 237, 255), distance.c_str());
                }
            } else {
                const auto label = std::to_string(i + 1);
                DrawRouteNumber(dl, at, size * .35f, IM_COL32(16, 110, 142, 255), label.c_str());
            }
            ++drawn;
        }
    }

    if (cfg.blip_show_waypoints) {
        for (const auto& wp : game::Waypoints::All()) {
            const float dx = wp.world[0] - snap.eye_world[0], dz = wp.world[2] - snap.eye_world[2];
            const auto at = proj.Project(dx, dz);
            if (!WithinMarkerRange(dx, dz) || !MarkerInView(at, wMin, wMax, size * .5f)) continue;
            DrawBlipIcon(dl, at, size, 0.f, BlipKind::Waypoint);
            ++drawn;
        }
    }
    // Log source changes once, so the active save and installed map can be checked in game.
    static std::string lastLevel;
    static std::size_t lastLocations = 0, lastRoute = 0;
    if (lastLevel != debug.level_id || lastLocations != debug.location_count || lastRoute != debug.route_points) {
        SM_INFO("Map markers %s: %zu fixed locations, %zu route points.",
                debug.level_id.c_str(), debug.location_count, debug.route_points);
        lastLevel = debug.level_id;
        lastLocations = debug.location_count;
        lastRoute = debug.route_points;
    }
    return drawn;
}

void DrawPlayerMarker(ImDrawList* dl, const ImVec2& center, float heading)
{
    const Config& cfg = GetConfig();
    // Same convention as every other blip, so the player cannot drift out of
    // sync with the traffic around it.
    const float   a   = BlipAngle(heading, heading, cfg.rotate_with_player);

    if (g_blipsTexture.Valid()) {
        DrawBlipIcon(dl, center, static_cast<float>(std::max(8, cfg.player_marker_px)), a,
                     BlipKind::Player);
        return;
    }

    // Vector fallback so the player stays locatable if blips.png is missing.

    const float theta = -a;
    const float ct = cosf(theta), st = sinf(theta);
    auto marker = [&](float dx, float dy) -> ImVec2 {
        return ImVec2(center.x + dx * ct - dy * st, center.y + dx * st + dy * ct);
    };
    const ImVec2 tip   = marker( 0.0f, -13.0f);
    const ImVec2 left  = marker(-9.0f,   9.0f);
    const ImVec2 right = marker( 9.0f,   9.0f);
    const ImVec2 notch = marker( 0.0f,   4.0f);

    dl->AddTriangleFilled(tip, right, notch, IM_COL32(235, 64, 52, 255));
    dl->AddTriangleFilled(tip, notch, left,  IM_COL32(255, 120, 110, 255));
    dl->AddTriangle(tip, right, left, IM_COL32(20, 20, 20, 220), 1.5f);
}

DebugInfo BuildDebugInfo() {
    DebugInfo info;
    {
        std::lock_guard<std::mutex> lk(g_detectionMutex);
        info.level_id = g_pendingLevelId;
    }
    info.satellite_ready = g_satelliteTexture.Valid();
    info.satellite_w     = g_satelliteTexture.width;
    info.satellite_h     = g_satelliteTexture.height;
    info.captured_srv    = g_capturedSRV != nullptr;
    if (g_download) {
        const auto status = g_download->GetStatus();
        info.download_active = status == MapDownloader::Status::Downloading;
        info.download_done   = status == MapDownloader::Status::Finished;
    }
    info.download_failed = g_cachePhase == CachePhase::Failed;
    info.blips_srv       = g_blipsTexture.srv;
    info.blips_w         = g_blipsTexture.width;
    info.blips_h         = g_blipsTexture.height;

    const auto snap = game::PlayerState::Current();
    info.player_valid   = snap.valid;
    info.player_world[0] = snap.eye_world[0];
    info.player_world[1] = snap.eye_world[1];
    info.player_world[2] = snap.eye_world[2];
    info.player_heading  = snap.heading_rad;
    info.heading_valid   = snap.heading_valid;
    info.route_points = game::Waypoints::Native()->size();
    return info;
}

} // namespace

void MinimapRenderer::Draw() {
    const bool drivingLevel = PollLevelIdFromRam();
    UpdateTracking(drivingLevel);
    if (drivingLevel && GetConfig().show_game_route)
        game::Waypoints::RefreshNative(GetConfig().game_route_slot);
    PollInput(drivingLevel);

    TryLoadBlips();

    const bool overlayVisible = G().overlayVisible.load(std::memory_order_acquire);

    bool levelReady = false;
    {
        std::lock_guard<std::mutex> lk(g_detectionMutex);
        levelReady = !g_pendingLevelId.empty() &&
                     g_pendingLevelId.find("main_menu") == std::string::npos;
    }

    if (levelReady) {
        RefreshCapture();
        ProcessCloudCache();
    }

    DebugInfo debug = BuildDebugInfo();

    const Config& cfg = GetConfig();
    auto snap = game::PlayerState::Current();
    ID3D11ShaderResourceView* srv = g_satelliteTexture.Valid() ? g_satelliteTexture.srv : g_capturedSRV;

    if (!overlayVisible || !drivingLevel || !levelReady || !srv || !snap.valid) {
        DebugOverlay::Draw(debug);
        return;
    }

    // Force a square minimap to avoid any UI stretch.
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    const auto placement = cfg.Placement(static_cast<int>(screen.x), static_cast<int>(screen.y));

    ImGui::SetNextWindowPos(ImVec2(float(placement.x), float(placement.y)), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(float(placement.size), float(placement.size)), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(cfg.opacity);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                                   ImGuiWindowFlags_NoInputs;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
    if (ImGui::Begin("##SnowMapMinimap", nullptr, flags)) {
        const ImVec2 contentSz = ImGui::GetContentRegionAvail();
        const ImVec2 wMin      = ImGui::GetWindowPos();
        const ImVec2 wMax      = ImVec2(wMin.x + contentSz.x, wMin.y + contentSz.y);
        ImDrawList*  dl        = ImGui::GetWindowDrawList();
        ImGui::PushClipRect(wMin, wMax, true);

        ImVec2 uvCenter(0.5f, 0.5f);
        float half_u = 0.5f, half_v = 0.5f;

        Projection proj;
        proj.center      = ImVec2(wMin.x + contentSz.x * 0.5f, wMin.y + contentSz.y * 0.5f);
        proj.half_extent = ImVec2(contentSz.x * 0.5f, contentSz.y * 0.5f);
        proj.rotate      = cfg.rotate_with_player && snap.heading_valid;

        if (g_satelliteTexture.Valid() && g_satelliteTexture.width > 0) {
            const float world_w = g_satelliteTexture.width  * 0.5f;
            const float world_h = g_satelliteTexture.height * 0.5f;
            uvCenter.x = (snap.eye_world[0] / world_w) + 0.5f;
            // Flip Z so north stays up in texture UV space.
            uvCenter.y = 0.5f - (snap.eye_world[2] / world_h);

            // Aspect ratio compensation to avoid texture stretching.
            const float aspect = float(g_satelliteTexture.width) / float(g_satelliteTexture.height);
            const float span_u = 1.0f / std::max(cfg.zoom, 0.01f);
            const float span_v = span_u * aspect;

            half_u = span_u * 0.5f;
            half_v = span_v * 0.5f;

            proj.world_w  = world_w;
            proj.world_h  = world_h;
            proj.world_ok = true;
        }

        proj.half_u = half_u;
        proj.half_v = half_v;

        // Convert engine heading to UI rotation and align north.
        const float rot = kOffset90 - snap.heading_rad;
        proj.cos_rot = cosf(rot);
        proj.sin_rot = sinf(rot);

        const int alpha = static_cast<int>(std::clamp(cfg.opacity, 0.f, 1.f) * 255.f + 0.5f);
        DrawMapBackground(dl, reinterpret_cast<ImTextureID>(srv), proj, uvCenter, wMin, wMax,
                          IM_COL32(255, 255, 255, alpha));

        debug.uv_center[0] = uvCenter.x;
        debug.uv_center[1] = uvCenter.y;
        debug.drawn_blips  = DrawMapMarkers(dl, proj, snap, wMin, wMax, debug);

        if (proj.world_ok && cfg.show_player_arrow) {
            if (snap.heading_valid) DrawPlayerMarker(dl, proj.center, snap.heading_rad);
            else dl->AddCircleFilled(proj.center, 4.f, IM_COL32(235, 64, 52, 255));
        }

        ImGui::PopClipRect();
    }
    ImGui::End();
    ImGui::PopStyleVar();

    DebugOverlay::Draw(debug);
}

void MinimapRenderer::OnConfigReloaded() {
    ReloadConfigFromDisk();
    ResetCloudCache();
    g_blipsTexture.Release();
    g_blipsLoadAttempted = false;
}

void MinimapRenderer::Shutdown() {
    GameMapIcons::Reset();
    ResetCloudCache();
    if (g_loadFuture.valid()) {
        g_loadFuture.wait();
        CollectDecodedMap();
    }
    {
        std::lock_guard<std::mutex> lk(g_detectionMutex);
        g_pendingLevelId.clear();
    }
    if (g_capturedSRV) { g_capturedSRV->Release(); g_capturedSRV = nullptr; }
    g_ignoredCapture.Reset();
    g_blipsTexture.Release();
}

void MinimapRenderer::OnLevelDetected(const std::string& levelId) {
    if (levelId.empty()) return;
    {
        std::lock_guard<std::mutex> lk(g_detectionMutex);
        if (g_pendingLevelId == levelId) return;
        g_pendingLevelId = levelId;
    }
    ResetCloudCache();
    DiscardCapture();
    game::PlayerState::Clear();
    game::Waypoints::OnLevelChanged(levelId);
}

ID3D11ShaderResourceView* MinimapRenderer::GetActiveMapSRV() { return g_satelliteTexture.srv; }

} // namespace snowmap::render
