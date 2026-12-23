#include "../src/asi/render/MapBackground.h"

#include <cstdlib>
#include <iostream>

using namespace snowmap::render;

namespace {
const ImTextureID imageId = static_cast<ImTextureID>(143);
const ImTextureID whiteId = static_cast<ImTextureID>(42);
constexpr ImVec2 minView(23, 35), maxView(235, 247);

void Check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

float Cross(ImVec2 a, ImVec2 b, ImVec2 c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

void TestView(ImVec2 center, float angle, float halfU, float halfV, int opacity, bool satellite = true) {
    Projection p;
    p.world_ok = satellite;
    p.world_w = 2048;
    p.world_h = 1024;
    p.center = {(minView.x + maxView.x) * .5f, (minView.y + maxView.y) * .5f};
    p.half_extent = {(maxView.x - minView.x) * .5f, (maxView.y - minView.y) * .5f};
    p.half_u = halfU;
    p.half_v = halfV;
    p.rotate = angle != 0;
    p.cos_rot = std::cos(angle);
    p.sin_rot = std::sin(angle);
    const auto tint = IM_COL32(255, 255, 255, opacity);
    ImGui::NewFrame();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->PushClipRect(minView, maxView, true);
    const auto flags = dl->Flags;
    DrawMapBackground(dl, imageId, p, center, minView, maxView, tint);
    Check(dl->Flags == flags, "Drawlist flags changed");
    dl->PopClipRect();
    ImGui::Render();

    for (const auto& cmd : dl->CmdBuffer) {
        if (!cmd.ElemCount)
            continue;
        Check(cmd.ClipRect.x == minView.x && cmd.ClipRect.y == minView.y && cmd.ClipRect.z == maxView.x &&
                  cmd.ClipRect.w == maxView.y,
              "Lost viewport scissor");
        for (unsigned i = 0; i < cmd.ElemCount; ++i) {
            const auto& v = dl->VtxBuffer[cmd.VtxOffset + dl->IdxBuffer[cmd.IdxOffset + i]];
            if (cmd.GetTexID() == imageId) {
                Check(v.uv.x >= 0 && v.uv.x <= 1 && v.uv.y >= 0 && v.uv.y <= 1, "Texture out of bounds");
                Check(v.col == tint, "Terrain lost user opacity");
            } else {
                Check(cmd.GetTexID() == whiteId && v.col == IM_COL32(0, 0, 0, 255),
                      "Exterior is not opaque black");
            }
        }
    }

    // Sample the emitted triangles as the GPU does. A UV-only clamp would pass a
    // vertex-bound test but repeat boundary texels instead of producing black pixels.
    for (int iy = 0; iy < 29; ++iy)
        for (int ix = 0; ix < 29; ++ix) {
            const ImVec2 at{minView.x + (ix + .271f) * (maxView.x - minView.x) / 29,
                            minView.y + (iy + .413f) * (maxView.y - minView.y) / 29};
            float qx = (at.x - p.center.x) / p.half_extent.x, qy = (at.y - p.center.y) / p.half_extent.y;
            float u = satellite ? center.x + (qx * p.cos_rot - qy * p.sin_rot) * halfU : (qx + 1) * .5f;
            float v = satellite ? center.y + (qx * p.sin_rot + qy * p.cos_rot) * halfV : (qy + 1) * .5f;
            const bool inside = u >= 0 && u <= 1 && v >= 0 && v <= 1;
            if (satellite && inside) {
                auto marker = p.Project((u - center.x) * p.world_w, -(v - center.y) * p.world_h);
                Check(std::abs(marker.x - at.x) < .001f && std::abs(marker.y - at.y) < .001f,
                      "Marker registration changed");
            }
            bool terrain = false, black = false;
            for (const auto& cmd : dl->CmdBuffer)
                for (unsigned i = 0; i < cmd.ElemCount; i += 3) {
                    auto vertex = [&](unsigned j) -> const ImDrawVert& {
                        return dl->VtxBuffer[cmd.VtxOffset + dl->IdxBuffer[cmd.IdxOffset + i + j]];
                    };
                    const auto& a = vertex(0);
                    const auto& b = vertex(1);
                    const auto& c = vertex(2);
                    const float size = Cross(a.pos, b.pos, c.pos);
                    if (std::abs(size) < .00001f)
                        continue;
                    const float wa = Cross(b.pos, c.pos, at) / size, wb = Cross(c.pos, a.pos, at) / size,
                                wc = 1 - wa - wb;
                    if (wa < -1e-6f || wb < -1e-6f || wc < -1e-6f)
                        continue;
                    if (cmd.GetTexID() == imageId) {
                        terrain = true;
                        Check(std::abs(wa * a.uv.x + wb * b.uv.x + wc * c.uv.x - u) < .0001f &&
                                  std::abs(wa * a.uv.y + wb * b.uv.y + wc * c.uv.y - v) < .0001f,
                              "Wrong terrain coordinate");
                    } else
                        black = true;
                }
            Check(black == !inside && terrain == (inside && opacity > 0),
                  "Incorrect inside/outside coverage");
        }
}
} // namespace

int main() {
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(480, 360);
    io.DeltaTime = 1.f / 60;
    io.IniFilename = nullptr;
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(whiteId);
    for (float a : {0.f, .7853982f, -1.2f, 1.5707963f}) {
        for (ImVec2 c : {ImVec2(.5f, .5f), ImVec2(.96f, .03f), ImVec2(-.04f, .7f), ImVec2(.5f, 1.08f),
                         ImVec2(3.2f, 2.1f)})
            TestView(c, a, .27f, .43f, 37);
        TestView({.5f, .5f}, a, .87f, .95f, 0);
    }
    TestView({.5f, .5f}, .6f, .5f, .5f, 128, false);
    ImGui::DestroyContext();
    std::cout << "25 clipped ImGui views and 21,025 coverage/UV samples passed.\n";
}
