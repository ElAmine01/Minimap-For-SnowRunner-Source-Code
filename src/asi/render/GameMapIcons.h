#pragma once

#include <string>

struct ID3D11Device;
struct ID3D11ShaderResourceView;

namespace snowmap::render {
struct GameIconRegion {
    ID3D11ShaderResourceView* texture = nullptr;
    float u0 = 0, v0 = 0, u1 = 0, v1 = 0, aspect = 1;
};

class GameMapIcons {
public:
    // Called on the rendering thread. UVs reference the original, upright game symbol.
    static bool Lookup(ID3D11Device* device, const std::string& iconId, GameIconRegion& out);
    static void Reset();
};
} // namespace snowmap::render
