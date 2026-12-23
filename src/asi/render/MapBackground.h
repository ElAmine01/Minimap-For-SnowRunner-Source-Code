#pragma once

#include <algorithm>
#include <cmath>
#include <imgui.h>

namespace snowmap::render {

/// Everything needed to place a world position on the minimap. Derived from the
/// same quantities the map quad is drawn with, so blips and terrain cannot
/// drift apart.
struct Projection {
    ImVec2 center{};
    ImVec2 half_extent{}; ///< half the minimap in screen pixels
    float world_w = 0.f;  ///< world units covered by the texture width
    float world_h = 0.f;
    float half_u = 0.5f;
    float half_v = 0.5f;
    float cos_rot = 1.f;
    float sin_rot = 0.f;
    bool rotate = false;
    bool world_ok = false;

    ImVec2 Project(float dx, float dz) const {
        return ProjectUv(dx / world_w, -dz / world_h);
    }

    ImVec2 ProjectUv(float uv_x, float uv_y) const {
        float qx = uv_x / half_u;
        float qy = uv_y / half_v;

        if (rotate) {
            // The map quad maps screen unit q to uv R(rot)*q, so going the other
            // way needs the inverse rotation.
            const float rx = qx * cos_rot + qy * sin_rot;
            const float ry = -qx * sin_rot + qy * cos_rot;
            qx = rx;
            qy = ry;
        }
        return ImVec2(center.x + qx * half_extent.x, center.y + qy * half_extent.y);
    }
};

// Cover the viewport in map space. The textured rectangle ends exactly at the
// atlas boundaries; only the four outside strips are opaque, including at low opacity.
inline void DrawMapBackground(ImDrawList* dl, ImTextureID texture, const Projection& proj, ImVec2 uvCenter,
                              ImVec2 viewMin, ImVec2 viewMax, ImU32 tint) {
    if (!proj.world_ok) {
        dl->AddImage(texture, viewMin, viewMax, ImVec2(0, 0), ImVec2(1, 1), tint);
        return;
    }
    const float extent = proj.rotate ? std::abs(proj.cos_rot) + std::abs(proj.sin_rot) : 1.f;
    const ImVec2 lo(uvCenter.x - extent * proj.half_u, uvCenter.y - extent * proj.half_v);
    const ImVec2 hi(uvCenter.x + extent * proj.half_u, uvCenter.y + extent * proj.half_v);
    const float left = std::clamp(0.f, lo.x, hi.x), right = std::clamp(1.f, lo.x, hi.x);
    const float top = std::clamp(0.f, lo.y, hi.y), bottom = std::clamp(1.f, lo.y, hi.y);
    auto point = [&](float u, float v) { return proj.ProjectUv(u - uvCenter.x, v - uvCenter.y); };
    auto outside = [&](float x0, float y0, float x1, float y1) {
        if (x1 > x0 && y1 > y0) {
            dl->AddQuadFilled(point(x0, y0), point(x1, y0), point(x1, y1), point(x0, y1),
                              IM_COL32(0, 0, 0, 255));
        }
    };
    // These quads share exact edges. Antialiasing separate polygons would leave
    // translucent seams between two black regions.
    const auto flags = dl->Flags;
    dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    outside(lo.x, lo.y, left, hi.y);
    outside(right, lo.y, hi.x, hi.y);
    outside(left, lo.y, right, top);
    outside(left, bottom, right, hi.y);
    dl->Flags = flags;
    if (right > left && bottom > top) {
        dl->AddImageQuad(texture, point(left, top), point(right, top), point(right, bottom),
                         point(left, bottom), ImVec2(left, top), ImVec2(right, top), ImVec2(right, bottom),
                         ImVec2(left, bottom), tint);
    }
}

} // namespace snowmap::render
