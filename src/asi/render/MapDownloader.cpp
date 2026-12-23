#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "MapDownloader.h"
#include "../core/Logger.h"

#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")

#include <array>
#include <fstream>

namespace snowmap::render {
namespace {

using HttpHandle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;

struct DownloadJob {
    std::string levelId;
    std::filesystem::path destination;
    std::weak_ptr<MapDownloader> owner;
    HMODULE module;
};

struct TempFile {
    wchar_t path[MAX_PATH]{};
    ~TempFile() { if (*path) DeleteFileW(path); }
};

bool Download(const DownloadJob& job) {
    HttpHandle session(WinHttpOpen(L"SnowMap/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                   WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0), WinHttpCloseHandle);
    if (!session) return false;
    WinHttpSetTimeouts(session.get(), 10000, 10000, 15000, 30000);
    HttpHandle connection(WinHttpConnect(session.get(), L"cdn2.maprunner.info",
                                         INTERNET_DEFAULT_HTTPS_PORT, 0), WinHttpCloseHandle);
    if (!connection) return false;

    const std::wstring url = L"/terrainimages/" + std::wstring(job.levelId.begin(), job.levelId.end()) + L"_map.png";
    HttpHandle request(WinHttpOpenRequest(connection.get(), L"GET", url.c_str(), nullptr,
                                          WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                          WINHTTP_FLAG_SECURE), WinHttpCloseHandle);
    if (!request || !WinHttpSendRequest(request.get(), L"Referer: https://3d.maprunner.info/\r\n", -1L,
                                        WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) return false;

    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) ||
        status != 200) {
        SM_ERROR("Map %s: HTTP %lu", job.levelId.c_str(), status);
        return false;
    }
    DWORD expected = 0;
    size = sizeof(expected);
    const bool hasLength = WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                                               WINHTTP_HEADER_NAME_BY_INDEX, &expected, &size, WINHTTP_NO_HEADER_INDEX) != FALSE;

    TempFile temp;
    if (!GetTempFileNameW(job.destination.parent_path().c_str(), L"map", 0, temp.path)) return false;
    std::ofstream file(std::filesystem::path(temp.path), std::ios::binary);
    if (!file) return false;
    std::array<char, 64 * 1024> buffer;
    unsigned long long total = 0;
    for (;;) {
        DWORD count = 0;
        if (job.owner.expired() || !WinHttpReadData(request.get(), buffer.data(),
                                                    static_cast<DWORD>(buffer.size()), &count)) return false;
        if (count == 0) break;
        if (!file.write(buffer.data(), count)) return false;
        total += count;
    }
    file.close();
    if (!file || (hasLength && total != expected) || !MapDownloader::IsCompletePng(temp.path) ||
        job.owner.expired()) return false;
    if (!MoveFileExW(temp.path, job.destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return false;
    *temp.path = L'\0';
    return true;
}

} // namespace

bool MapDownloader::IsCompletePng(const std::filesystem::path& path) {
    static constexpr std::array<unsigned char, 8> signature{137, 80, 78, 71, 13, 10, 26, 10};
    static constexpr std::array<unsigned char, 12> end{0, 0, 0, 0, 'I', 'E', 'N', 'D', 174, 66, 96, 130};
    std::ifstream input(path, std::ios::binary);
    std::array<unsigned char, 8> header;
    std::array<unsigned char, 12> footer;
    if (!input.read(reinterpret_cast<char*>(header.data()), header.size()) || header != signature) return false;
    input.seekg(-static_cast<std::streamoff>(footer.size()), std::ios::end);
    return input.read(reinterpret_cast<char*>(footer.data()), footer.size()) && footer == end;
}

std::shared_ptr<MapDownloader> MapDownloader::Start(const std::string& levelId,
                                                     const std::filesystem::path& destination) {
    auto owner = std::make_shared<MapDownloader>();
    auto job = std::make_unique<DownloadJob>(DownloadJob{levelId, destination, owner, nullptr});
    // A worker can outlive its map and the render callback that started it.
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&Start), &job->module)) {
        owner->status = Status::Failed;
        return owner;
    }
    auto run = [](PTP_CALLBACK_INSTANCE instance, void* context) {
        std::unique_ptr<DownloadJob> job(static_cast<DownloadJob*>(context));
        FreeLibraryWhenCallbackReturns(instance, job->module);
        bool success = false;
        try {
            success = !job->owner.expired() && Download(*job);
        } catch (const std::exception& e) {
            SM_ERROR("Map %s: %s", job->levelId.c_str(), e.what());
        }
        if (auto owner = job->owner.lock()) {
            owner->status = success ? Status::Finished : Status::Failed;
            if (!success) SM_ERROR("Map download failed: %s", job->levelId.c_str());
        }
    };
    if (TrySubmitThreadpoolCallback(run, job.get(), nullptr)) {
        job.release();
    } else {
        FreeLibrary(job->module);
        owner->status = Status::Failed;
    }
    return owner;
}

} // namespace snowmap::render
