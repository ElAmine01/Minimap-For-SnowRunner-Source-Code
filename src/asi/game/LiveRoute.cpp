#include "LiveRoute.h"
#include "LiveRouteData.h"

#if defined(_M_X64) && defined(_MSC_VER)
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <atomic>
#include <mutex>
#include <new>
#include <cstring>

#pragma comment(lib, "bcrypt.lib")

namespace snowmap::game {
namespace {
using namespace live_route_detail;

std::once_flag g_verifyBuild;
std::atomic<const Header*> g_verifiedHeader{nullptr};

// Steam build 26218478. The read-only waypoint source is enabled only for this exact executable.
constexpr std::uintptr_t RouteRva = 0x02A594D8;
constexpr DWORD GameFileSize = 46810152;
constexpr std::array<unsigned char, 32> GameSha256{
    0xD4,0x66,0x23,0xB2,0x38,0x08,0xD1,0x9A,0x40,0xF7,0xEB,0xEE,0xC1,0x53,0x32,0xD1,
    0x1F,0x97,0x31,0x76,0x37,0xEC,0x4D,0x4E,0x07,0x2A,0x50,0x1B,0xC7,0x8A,0x77,0xC8
};

bool KnownExecutable(HMODULE module) {
    std::array<wchar_t, 32768> path;
    const DWORD length = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) return false;
    const HANDLE file = CreateFileW(path.data(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    const bool exactSize = GetFileSizeEx(file, &size) && size.QuadPart == GameFileSize;
    const HANDLE mapping = exactSize ? CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr) : nullptr;
    CloseHandle(file);
    if (!mapping) return false;
    const auto view = static_cast<unsigned char*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, GameFileSize));
    CloseHandle(mapping);
    if (!view) return false;
    BCRYPT_ALG_HANDLE algorithm{};
    std::array<unsigned char, 32> digest{};
    bool matches = false;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0) {
        matches = BCryptHash(algorithm, nullptr, 0, view, GameFileSize, digest.data(),
                             static_cast<ULONG>(digest.size())) >= 0 && digest == GameSha256;
        BCryptCloseAlgorithmProvider(algorithm, 0);
    }
    UnmapViewOfFile(view);
    return matches;
}

const Header* VerifiedRouteHeader() {
    const auto module = GetModuleHandleW(nullptr);
    if (!module || module != GetModuleHandleW(L"SnowRunner.exe") || !KnownExecutable(module))
        return nullptr;
    const auto base = reinterpret_cast<const unsigned char*>(module);
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || dos->e_lfanew > 0x1000) return nullptr;
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt->FileHeader.TimeDateStamp != 0x6ADB8627 || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        nt->OptionalHeader.SizeOfImage != 0x02E07000 || nt->OptionalHeader.CheckSum != 0x02CA649C)
        return nullptr;
    return reinterpret_cast<const Header*>(base + RouteRva);
}

int OnReadException(DWORD code) {
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR
        ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}

// All three reads are confined to the current process and the game's checked route container.
// A disappearing level or a concurrent edit may invalidate an otherwise valid object.
struct GameRoute {
    const Header* header;

    bool ReadHeader(Header& result) const {
        __try {
            std::atomic_signal_fence(std::memory_order_acq_rel);
            std::memcpy(&result, header, sizeof(result));
            return true;
        } __except (OnReadException(GetExceptionCode())) { return false; }
    }

    bool ReadEntries(std::uint64_t address, std::size_t count, Entry* result) const {
        __try {
            std::atomic_signal_fence(std::memory_order_acq_rel);
            std::memcpy(result, reinterpret_cast<const void*>(address), count * sizeof(Entry));
            return true;
        } __except (OnReadException(GetExceptionCode())) { return false; }
    }

    bool ReadTarget(std::uint64_t address, Target& result) const {
        const auto object = reinterpret_cast<const unsigned char*>(address);
        __try {
            std::atomic_signal_fence(std::memory_order_acq_rel);
            std::memcpy(&result.flags, object + 0x10, sizeof(result.flags));
            std::memcpy(result.position, object + 0x38, sizeof(result.position));
            return true;
        } __except (OnReadException(GetExceptionCode())) { return false; }
    }
};
}

void InitializeLiveRoute() {
    std::call_once(g_verifyBuild, [] {
        g_verifiedHeader.store(VerifiedRouteHeader(), std::memory_order_release);
    });
}

std::optional<std::vector<Waypoint>> ReadLiveRoute() {
    const Header* header = g_verifiedHeader.load(std::memory_order_acquire);
    if (!header) return std::nullopt;
    GameRoute source{header};
    try { return live_route_detail::ReadStable(source); }
    catch (const std::bad_alloc&) { return std::nullopt; }
}
} // namespace snowmap::game
#else
namespace snowmap::game {
void InitializeLiveRoute() {}
std::optional<std::vector<Waypoint>> ReadLiveRoute() { return std::nullopt; }
}
#endif
