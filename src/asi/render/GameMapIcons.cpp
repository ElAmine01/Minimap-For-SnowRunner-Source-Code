#include "GameMapIcons.h"
#include "TextureLoader.h"
#include "../core/Logger.h"

#include <windows.h>
#include <nlohmann/json.hpp>
#include <array>
#include <filesystem>
#include <fstream>
#include <unordered_map>

namespace snowmap::render {
namespace {
LoadedTexture atlas;
ID3D11Device* deviceUsed = nullptr;
std::unordered_map<std::string, GameIconRegion> regions;

void Load(ID3D11Device* device) {
    std::wstring exe(32768, L'\0');
    DWORD len = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (!len || len >= exe.size()) return;
    exe.resize(len);
    const auto cache = std::filesystem::path(exe).parent_path() / "SnowMap" / "cache";
    const auto path = cache / "ui_icons.json";
    std::error_code ec;
    if (std::filesystem::file_size(path, ec) > 1024 * 1024 || ec) return;
    std::ifstream input(path);
    auto info = nlohmann::json::parse(input, nullptr, false);
    if (!info.is_object() || info.value("version", 0) != 1) return;
    const auto filename = info.value("png", std::string());
    // The generator publishes a new content-addressed PNG before switching the index.
    if (filename.size() != 29 || filename.compare(0, 9, "ui_icons_") ||
        filename.compare(25, 4, ".png") ||
        filename.substr(9, 16).find_first_not_of("0123456789abcdef") != std::string::npos) return;
    if (!info.contains("icons") || !info["icons"].is_object()) return;
    atlas = LoadImageFromDisk(device, (cache / filename).u8string(), false);
    if (!atlas.Valid()) return;
    for (const auto& entry : info["icons"].items()) {
        const auto& box = entry.value();
        if (!box.is_array() || box.size() != 4) continue;
        auto rect = box.get<std::array<int, 4>>();
        auto [x, y, right, bottom] = rect;
        if (x < 0 || y < 0 || right <= x || bottom <= y || right > atlas.width || bottom > atlas.height) continue;
        float w = static_cast<float>(atlas.width), h = static_cast<float>(atlas.height);
        regions.emplace(entry.key(), GameIconRegion{atlas.srv, x/w, y/h, right/w, bottom/h,
                                                     float(right-x)/float(bottom-y)});
    }
}
} // namespace

bool GameMapIcons::Lookup(ID3D11Device* device, const std::string& iconId, GameIconRegion& out) {
    if (!device || iconId.empty()) return false;
    if (deviceUsed != device) {
        Reset();
        deviceUsed = device;
        try { Load(device); }
        catch (const std::exception&) { regions.clear(); atlas.Release(); }
        if (regions.empty()) SM_WARN("Local game icon atlas unavailable. Run install_minimap.bat to build SnowMap/cache/ui_icons.json.");
        else SM_INFO("Loaded %zu original game icons (%dx%d) from SnowMap/cache/ui_icons.json.",
                     regions.size(), atlas.width, atlas.height);
    }
    const auto it = regions.find(iconId);
    if (it == regions.end()) return false;
    out = it->second;
    return true;
}

void GameMapIcons::Reset() {
    regions.clear();
    atlas.Release();
    deviceUsed = nullptr;
}
} // namespace snowmap::render
