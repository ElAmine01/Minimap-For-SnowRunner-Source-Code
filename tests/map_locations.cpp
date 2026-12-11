#include "../src/asi/game/MapLocations.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <vector>

using snowmap::LocationKind;
using snowmap::MapLocations;
using Bytes = std::vector<std::uint8_t>;

template<typename T>
void Put(Bytes& bytes, T value) {
    auto p = reinterpret_cast<const std::uint8_t*>(&value);
    bytes.insert(bytes.end(), p, p + sizeof(value));
}

void Word(Bytes& bytes, const std::string& value) {
    Put(bytes, static_cast<std::uint16_t>(value.size() + 1));
    bytes.insert(bytes.end(), value.begin(), value.end());
    bytes.push_back(0);
}

void Place(Bytes& scene, const std::string& id, const std::string& icon, float x, float z) {
    for (float value : {x, z, 0.f, 1.f, -1.f}) Put(scene, value);
    Word(scene, id);
    Word(scene, icon + "30");
    Word(scene, icon + "40");
    Word(scene, "UI_NAME");
}

void ZipEntry(Bytes& pak, const std::string& name, const Bytes& content, std::uint16_t method = 0) {
    // The local entry header is the part of the stock PAK format the reader uses.
    Put(pak, std::uint32_t(0x04034b50));
    Put(pak, std::uint16_t(20));
    Put(pak, std::uint16_t(0));
    Put(pak, method);
    Put(pak, std::uint32_t(0));
    Put(pak, std::uint32_t(0));
    Put(pak, static_cast<std::uint32_t>(content.size()));
    Put(pak, static_cast<std::uint32_t>(content.size()));
    Put(pak, static_cast<std::uint16_t>(name.size()));
    Put(pak, std::uint16_t(0));
    pak.insert(pak.end(), name.begin(), name.end());
    pak.insert(pak.end(), content.begin(), content.end());
}

bool Fixtures(const std::filesystem::path& destination) {
    auto read = [&](const Bytes& pak) {
        std::ofstream out(destination, std::ios::binary);
        out.write(reinterpret_cast<const char*>(pak.data()), static_cast<std::streamsize>(pak.size()));
        out.close();
        return MapLocations::ReadArchive(destination);
    };
    Bytes scene;
    Place(scene, "US_19_01_FUEL", "fuelStationImg", -321.5f, 19.25f);
    Place(scene, "US_19_01_FUEL", "fuelStationImg", -321.5f, 19.25f);
    Place(scene, "US_19_01_UNRECOGNIZED", "unrelated", 1, 2);
    Place(scene, "US_19_01_FLYING", "taskImg", std::numeric_limits<float>::quiet_NaN(), 0);
    Place(scene, "US_19_01_POWER_CONTRACT_DELIVERY", "regionalSponsor", 24, 35);
    Place(scene, "RU_02_02_LOGS_01", "lumberjackImg", 30, 20);
    Place(scene, "RU_02_02_FACTORY", "factoryImg", 20, 10);
    Place(scene, "US_19_01_TRUNCATED", "taskImg", 7, 8);
    scene.pop_back();
    Bytes pak;
    ZipEntry(pak, "other_file", {1, 2, 3});
    ZipEntry(pak, "[scene]\\data_for_ssl.bin", scene);
    auto markers = read(pak);
    if (markers.size() != 4 || markers[0].kind != LocationKind::Fuel ||
        markers[0].x != -321.5f || markers[0].z != 19.25f ||
        markers[1].kind != LocationKind::Contract || markers[1].label != "POWER CONTRACT DELIVERY" ||
        markers[1].iconId != "regionalSponsor30" || markers[2].kind != LocationKind::Timber ||
        markers[2].iconId != "lumberjackImg30" || markers[3].kind != LocationKind::CargoSites ||
        markers[3].iconId != "factoryImg30") return false;
    pak.pop_back(); // file shorter than the declared member size
    if (!read(pak).empty()) return false;
    pak.clear();
    ZipEntry(pak, "[scene]/data_for_ssl.bin", scene, 8);
    return read(pak).empty() && MapLocations::ForLevel("../level_us_19_01")->empty();
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Pass a new temporary fixture path, then optionally a folder of stock level PAKs.\n";
        return 2;
    }
    const std::filesystem::path temp(argv[1]);
    if (std::filesystem::exists(temp)) return 2;
    bool ok = Fixtures(temp);
    std::filesystem::remove(temp);
    if (!ok) return 1;
    std::cout << "Parser fixtures passed\n";
    if (argc == 2) return 0;
    std::array<size_t, static_cast<size_t>(LocationKind::Count)> counts{};
    size_t levels = 0, withLocations = 0;
    for (const auto& file : std::filesystem::directory_iterator(argv[2])) {
        auto name = file.path().filename().string();
        if (name.rfind("level_", 0) != 0 || file.path().extension() != ".pak") continue;
        ++levels;
        auto found = MapLocations::ReadArchive(file.path());
        if (!found.empty()) ++withLocations;
        for (const auto& mark : found) ++counts.at(static_cast<size_t>(mark.kind));
        if (name == "level_us_19_01.pak" || name == "level_us_01_01.pak") {
            if (found.empty()) return 1;
            std::cout << name << ": " << found.size() << " locations\n";
        }
    }
    std::cout << withLocations << "/" << levels << " level archives with locations, counts in LocationKind order:";
    for (auto number : counts) std::cout << " " << number;
    std::cout << "\n";
    return withLocations == 0 ? 1 : 0;
}
