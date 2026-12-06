#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <random>
#include <vector>

namespace core {

class GifPicker {
public:
    GifPicker();
    explicit GifPicker(uint32_t seed);

    void SetFolder(const std::filesystem::path& folder);
    const std::filesystem::path& Folder() const { return folder_; }

    void Refresh();
    static bool ScanFolder(const std::filesystem::path& folder,
                           std::vector<std::filesystem::path>& out_files);
    void ApplyScannedFiles(std::vector<std::filesystem::path> scanned);
    size_t Count() const { return files_.size(); }

    std::optional<std::filesystem::path> NextGif();
    std::optional<std::filesystem::path> NextGifCached();
    std::vector<std::filesystem::path> PickCandidatesCached(size_t max_count);
    void MarkPicked(const std::filesystem::path& chosen);

private:
    void RefillBag();

    std::filesystem::path folder_;
    std::vector<std::filesystem::path> files_;
    std::vector<std::filesystem::path> bag_;
    std::filesystem::path last_picked_;
    std::mt19937 rng_;
};

}  // namespace core
