#pragma once

#include "Waypoints.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace snowmap::game::live_route_detail {

struct Header {
    std::uint64_t entries;
    std::int32_t count;
    std::int32_t capacity;
};

struct Entry {
    std::uint64_t taggedObject;
    std::uint64_t reserved[2];
};

struct Target {
    std::uint16_t flags;
    float position[3];
};

static_assert(sizeof(Header) == 16 && sizeof(Entry) == 24);
constexpr int MaxRouteEntries = 128;
constexpr int MaxRouteCapacity = 4096;
constexpr std::uint64_t MaxUserAddress = 0x00007FFFFFFFFFFFull;

inline bool ValidRange(std::uint64_t address, std::size_t length) {
    return address >= 0x10000 && address <= MaxUserAddress &&
           length > 0 && length - 1 <= MaxUserAddress - address;
}

inline bool SameHeader(const Header& a, const Header& b) {
    return a.entries == b.entries && a.count == b.count && a.capacity == b.capacity;
}

struct Reading {
    Header header;
    std::vector<std::uint64_t> identities;
    std::vector<Waypoint> points;
};

template <typename Source>
std::optional<Reading> ReadOnce(Source& source) {
    Header header{};
    if (!source.ReadHeader(header) || header.count < 0 || header.count > MaxRouteEntries ||
        header.capacity < header.count || header.capacity > MaxRouteCapacity) return std::nullopt;
    if (header.capacity == 0) {
        if (header.entries != 0) return std::nullopt;
    } else if ((header.entries & 7) != 0 ||
               !ValidRange(header.entries, sizeof(Entry) * static_cast<std::size_t>(header.capacity))) {
        return std::nullopt;
    }

    Reading result{header, {}, {}};
    const auto count = static_cast<std::size_t>(header.count);
    if (count > 1) {
        std::vector<Entry> entries(count);
        if (!source.ReadEntries(header.entries, count, entries.data())) return std::nullopt;
        result.identities.reserve(count - 1);
        result.points.reserve(count - 1);
        // Slot zero is the route origin; the game can release its handle while targets remain.
        for (std::size_t i = 1; i < count; ++i) {
            // Bits 48..55 are the game's handle tag; retain all other bits.
            const auto object = entries[i].taggedObject & 0xFF00FFFFFFFFFFFFull;
            if ((object & 7) != 0 || !ValidRange(object, 0x44)) return std::nullopt;
            Target target{};
            if (!source.ReadTarget(object, target) || (target.flags & 5) != 1)
                return std::nullopt;
            result.identities.push_back(entries[i].taggedObject);
            const double x = static_cast<double>(target.position[0]) * 150.0;
            const double z = static_cast<double>(target.position[2]) * 150.0;
            constexpr auto maxFloat = (std::numeric_limits<float>::max)();
            if (!std::isfinite(x) || !std::isfinite(z) || !std::isfinite(target.position[1]) ||
                std::abs(x) > maxFloat || std::abs(z) > maxFloat) return std::nullopt;
            result.points.push_back({{static_cast<float>(x), 0.f, static_cast<float>(z)}});
        }
    }
    Header after{};
    if (!source.ReadHeader(after) || !SameHeader(header, after)) return std::nullopt;
    return result;
}

template <typename Source>
std::optional<std::vector<Waypoint>> ReadStable(Source& source) {
    auto first = ReadOnce(source);
    if (!first) return std::nullopt;
    auto second = ReadOnce(source);
    if (!second || !SameHeader(first->header, second->header) ||
        first->identities != second->identities || first->points.size() != second->points.size())
        return std::nullopt;
    for (std::size_t i = 0; i < first->points.size(); ++i) {
        const auto& a = first->points[i].world;
        const auto& b = second->points[i].world;
        if (a[0] != b[0] || a[2] != b[2]) return std::nullopt;
    }
    return std::move(second->points);
}

} // namespace snowmap::game::live_route_detail
