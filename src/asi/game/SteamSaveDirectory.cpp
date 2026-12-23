#include "NativeRouteSave.h"
#include <windows.h>

namespace snowmap::game {
namespace fs = std::filesystem;

fs::path SteamSaveDirectory() {
    // When launched outside Steam, do not show a different installation's saves.
    wchar_t appId[32]{};
    const DWORD appLength = GetEnvironmentVariableW(L"SteamAppId", appId, 32);
    if (appLength) {
        if (appLength >= 32 || std::wstring(appId) != L"1465360") return {};
    } else {
        wchar_t exe[MAX_PATH]{};
        const auto len = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (!len || len >= MAX_PATH) return {};
        bool steamLibrary = false;
        for (const auto& part : fs::path(exe)) {
            if (_wcsicmp(part.c_str(), L"steamapps") == 0) steamLibrary = true;
        }
        if (!steamLibrary) return {};
    }

    DWORD user = 0, userBytes = sizeof(user);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", L"ActiveUser",
                     RRF_RT_REG_DWORD, nullptr, &user, &userBytes) != ERROR_SUCCESS || !user) return {};
    wchar_t steamPath[32768];
    DWORD pathBytes = sizeof(steamPath);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath",
                     RRF_RT_REG_SZ, nullptr, steamPath, &pathBytes) != ERROR_SUCCESS) return {};
    return fs::path(steamPath) / L"userdata" / std::to_wstring(user) / L"1465360" / L"remote";
}
} // namespace snowmap::game
