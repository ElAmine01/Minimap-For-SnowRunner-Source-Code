# SnowMap — Minimap Mod for SnowRunner

An ASI proxy DLL mod (`dinput8.dll`) providing a real-time minimap overlay for SnowRunner (PC / Steam / Epic). It hooks into DirectX 11 to render a 4K satellite map or a shader-colorized splatmap using Dear ImGui, tracking the player's exact vehicle coordinates.

![Platform](https://img.shields.io/badge/platform-Windows%20x64-blue)
![Tech](https://img.shields.io/badge/tech-C%2B%2B%20%7C%20DX11%20%7C%20ImGui-green)
![Input](https://img.shields.io/badge/input-Keyboard%20%7C%20XInput-orange)

---

## Technical Implementation (Context for AI/Devs)

SnowRunner executable is protected by **Denuvo** (encrypted `.text` section, runtime vtable filling). Static offsets for code or instances are invalid. This mod relies entirely on robust runtime methods:

- **Game updates.** The mod rediscovers the game globals when the executable changes. If an update changes the layout of the truck or session data, a driving test and possibly a code change are still required.
- **Level detection.** The active level is sampled twice per second. A missing session or the main menu suspends tracking.
- **Map Textures (Cloud Cache):** Asynchronously downloads pre-assembled 4K map PNGs from an external CDN to a local `SnowMap/cache/` directory to bypass proprietary swizzled UI textures (`gfx.pak`).
- **Live vehicle tracking.** The renderer samples the truck position and heading from game memory at most once every 33 ms. The bearing is the horizontal projection of the model +X axis, including when reversing or driving on a side slope. It hides the marker on an invalid sample and resumes on the next usable sample. When the truck’s nose is vertical, its horizontal bearing is undefined. The map stays north-up and a dot marks the truck. Save files describe vehicles at the last save. The documented [dashboard telemetry format](https://github.com/andizla/snowrunner-dashboard/blob/main/docs/SnowRunnerGauges_State.h) lacks world coordinates and heading.
- **Map markers.** The renderer pairs locations in the installed level archives with the original UI symbol for each site or its category. The local icon cache contains `ui_icons.json` and a content-addressed PNG generated from the installed `gfx.pak`.
- **Route progress.** The live game route supplies the ordered targets. When route data is only available from a Steam save, continuous truck motion within four metres of the next target advances the displayed route. Manual pins belong to the current level.
- **Static UV Math:** Exploits the engine's exact 1:2 meter-to-pixel ratio. The center of the 4K map is always `X=0, Z=0`, making GPU Xform matrix extraction completely obsolete.
- **XInput Controller Support:** Fully supports Xbox and PlayStation controllers (via Steam Input / DS4Windows) natively for seamless minimap navigation and zooming.
- **Overlay:** Uses MinHook on `IDXGISwapChain::Present` to draw a stylized, rotate-aware ImGui minimap completely independently of the game's internal render passes.

---

## Architecture

```text
game.exe
 └─ dinput8.dll (Proxy)
     └─ LoadLibrary("SnowMap.asi")
         ├─ hooks/DXGIHook           -> IDXGISwapChain::Present (ImGui Render)
         ├─ hooks/D3D11Hook          -> ID3D11Device::CreateTexture2D (Map sync signal)
         ├─ game/PlayerState         -> Latest validated truck position and heading
         ├─ game/MapLocations        -> Sites and categories from installed level archives
         ├─ game/Waypoints           -> Live game route, save fallback and manual pins
         ├─ render/GameMapIcons      -> Original game symbols from the local atlas
         ├─ game/MemoryScan          -> Region snapshot + RTTI walk shared by the scanners
         ├─ game/OffsetScanner       -> Background discovery of the engine globals
         ├─ render/MinimapRenderer   -> Orchestrator (ImGui, UV Math, AddImageQuad Rotation, XInput)
         ├─ render/BlipAtlas         -> blips.png cell -> UV lookup
         ├─ render/DebugOverlay      -> F7 diagnostics + live settings editor
         └─ render/MapDownloader     -> WinHTTP CDN background downloader

```

## Controls

| Key | Action |
| --- | --- |
| `F5` | Toggle the minimap |
| `F6` | Reload `SnowMap/options.json` |
| `F7` | Open or close SnowMap settings and diagnostics |
| `F8` | Refresh the game route |
| `Shift+F8` | Place a manual pin at the current truck position |
| `+` / `-` | Zoom in / out |

The keyboard bindings use Windows virtual-key codes in `options.json`. With a custom `waypoint_key`, hold Shift with that key to place a manual pin. The optional XInput setting `pad_waypoint_btn` places a manual pin directly.

Open **F7 > Map layout** to choose a corner, set the horizontal and vertical inset, and resize the minimap. Choose **North up (rotating arrow)** for a fixed map or **Truck up (rotating map)** to keep the truck pointing up. Layout changes, icon filters, minimap visibility and zoom save automatically in `SnowMap/options.json`. You can close F7 immediately. Use **F6** after editing the file by hand.

Under **F7 > Map icons**, **Show map icons** controls the marker layer. The group switches cover garages, repair stations, fuel stations, tasks, contract sites, contests, watchtowers, gateways, warehouses, trailer stores, upgrades, logging sites, and cargo and production sites. SnowMap reads locations from the installed level data and uses map symbols from your copy of the game. A switch controls the locations and symbol variants in its group. Static site visibility is independent of mission progress.

**Show game route** displays the ordered targets from the world map. On Steam build 26218478 the minimap checks the live game route ten times per second while enabled. Adding, moving or removing a target is picked up on the next successful read. **F7 > Waypoints** shows the route source and distance to each target. **F8** requests an immediate refresh. When the live route is unavailable at level entry, SnowMap can read the Steam save. **Fallback save slot** selects that file. Saved routes reflect changes when the game writes the slot.

**Shift+F8** places an immediate manual pin at the truck. **Manual waypoint pins** toggles those pins separately. Under **F7 > Waypoints**, **Clear manual pins** removes them. Manual pins are cleared on a level change.

## Build Instructions

### Requirements

- Visual Studio 2022
- CMake >= 3.20
- Windows SDK

### Reproduce the Windows x64 Release build

Run these commands from the source checkout in a Visual Studio 2022 developer terminal with CMake on PATH. The dependency revisions below were used for the Hotfix 44.2 build.

~~~powershell
git clone --depth 1 --branch v1.3.4 https://github.com/TsudaKageyu/minhook.git third_party/MinHook
git clone --depth 1 --branch v1.91.9b-docking https://github.com/ocornut/imgui.git third_party/imgui
git clone --depth 1 --branch oct2024 https://github.com/microsoft/DirectXTK.git third_party/DirectXTK
git clone --depth 1 --branch v3.12.0 https://github.com/nlohmann/json.git third_party/json
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DJSON_DIR:PATH=third_party/json/single_include
cmake --build build --config Release --target snowmap_proxy snowmap_asi --parallel 4
~~~

Both binaries are staged under `build/dist/`. The distribution installer prepares the icon cache from the local game archives using Windows Python 3.13 or 3.14. To prepare it separately, run the icon generator from the distribution checkout with the paths to the installed archive and cache directory.

```powershell
py -3.14 tools\build_game_icons.py --prepare "D:\SteamLibrary\steamapps\common\SnowRunner\preload\paks\client\gfx.pak" "D:\SteamLibrary\steamapps\common\SnowRunner\Sources\Bin\SnowMap\cache"
```

With the game closed, copy the new `SnowMap.asi` alongside the existing Ultimate ASI Loader.

## ⚠️ Antivirus & False Positives

Because this mod uses a proxy DLL (dinput8.dll), reads the game's RAM to track your truck, and connects to the internet to download the map, Windows Defender or your Antivirus may flag it as a virus (e.g., GameHack or Trojan).
This is a 100% False Positive. The mod is completely open-source. To install it, you may need to add the SnowRunner Bin folder to your Antivirus exceptions/exclusions.