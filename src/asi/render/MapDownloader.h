#pragma once
#include <atomic>
#include <filesystem>
#include <memory>
#include <string>

namespace snowmap::render {

class MapDownloader {
public:
    enum class Status { Downloading, Finished, Failed };

    // Each map request owns its status. Dropping the last handle cancels its work.
    static std::shared_ptr<MapDownloader> Start(const std::string& levelId,
                                                const std::filesystem::path& destination);
    static bool IsCompletePng(const std::filesystem::path& path);
    Status GetStatus() const { return status.load(); }

private:
    std::atomic<Status> status{Status::Downloading};
};

} // namespace snowmap::render
