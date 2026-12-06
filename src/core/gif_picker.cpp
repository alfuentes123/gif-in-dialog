#include "core/gif_picker.h"

#include <algorithm>
#include <cctype>
#include <system_error>

namespace core {

namespace {

bool IsGifExtension(const std::filesystem::path& p) {
    const auto ext_path = p.extension();
    const auto& ext = ext_path.native();
    return ext.size() == 4 &&
           ext[0] == static_cast<std::filesystem::path::value_type>('.') &&
           (ext[1] == static_cast<std::filesystem::path::value_type>('g') ||
            ext[1] == static_cast<std::filesystem::path::value_type>('G')) &&
           (ext[2] == static_cast<std::filesystem::path::value_type>('i') ||
            ext[2] == static_cast<std::filesystem::path::value_type>('I')) &&
           (ext[3] == static_cast<std::filesystem::path::value_type>('f') ||
            ext[3] == static_cast<std::filesystem::path::value_type>('F'));
}

bool IsHiddenDotfile(const std::filesystem::path& p) {
    const auto name_path = p.filename();
    const auto& name = name_path.native();
    return !name.empty() && name.front() == static_cast<std::filesystem::path::value_type>('.');
}

}  // namespace

GifPicker::GifPicker() : rng_(std::random_device{}()) {}

GifPicker::GifPicker(uint32_t seed) : rng_(seed) {}

void GifPicker::SetFolder(const std::filesystem::path& folder) {
    if (folder_ != folder) {
        folder_ = folder;
        files_.clear();
        bag_.clear();
        last_picked_.clear();
    }
    Refresh();
}

bool GifPicker::ScanFolder(const std::filesystem::path& folder,
                           std::vector<std::filesystem::path>& out_files) {
    out_files.clear();
    if (folder.empty()) {
        return true;
    }

    std::error_code ec;
    const bool dir_exists = std::filesystem::exists(folder, ec);
    if (ec) {
        return false;
    }
    if (!dir_exists) {
        return true;
    }
    const bool is_dir = std::filesystem::is_directory(folder, ec);
    if (ec) {
        return false;
    }
    if (!is_dir) {
        return true;
    }

    std::vector<std::filesystem::path> scanned;
    auto options = std::filesystem::directory_options::skip_permission_denied;
    std::filesystem::recursive_directory_iterator it(folder, options, ec);
    if (ec) {
        return false;
    }
    std::filesystem::recursive_directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        const auto& entry = *it;
        if (IsHiddenDotfile(entry.path())) {
            std::error_code entry_ec;
            if (entry.is_directory(entry_ec) || entry_ec) {
                it.disable_recursion_pending();
            }
            continue;
        }
        std::error_code entry_ec;
        if (entry.is_regular_file(entry_ec) && !entry_ec && IsGifExtension(entry.path())) {
            scanned.push_back(entry.path());
        }
    }
    if (ec) {
        return false;
    }

    std::sort(scanned.begin(), scanned.end());
    out_files = std::move(scanned);
    return true;
}

void GifPicker::ApplyScannedFiles(std::vector<std::filesystem::path> scanned) {
    if (!std::is_sorted(scanned.begin(), scanned.end())) {
        std::sort(scanned.begin(), scanned.end());
    }
    if (scanned != files_) {
        files_ = std::move(scanned);
        bag_.clear();
    }
}

void GifPicker::Refresh() {
    std::vector<std::filesystem::path> scanned;
    if (ScanFolder(folder_, scanned)) {
        ApplyScannedFiles(std::move(scanned));
    }
}

void GifPicker::RefillBag() {
    bag_ = files_;
    if (bag_.size() <= 1) {
        return;
    }
    std::shuffle(bag_.begin(), bag_.end(), rng_);
    // Note: NextGifCached pops from back(), so check bag_.back() against last_picked_
    if (!last_picked_.empty() && bag_.back() == last_picked_) {
        std::swap(bag_.front(), bag_.back());
    }
}

std::optional<std::filesystem::path> GifPicker::NextGifCached() {
    if (files_.empty()) {
        return std::nullopt;
    }
    if (bag_.empty()) {
        RefillBag();
    }
    if (bag_.empty()) {
        return std::nullopt;
    }
    std::filesystem::path chosen = std::move(bag_.back());
    bag_.pop_back();
    last_picked_ = chosen;
    return chosen;
}

std::vector<std::filesystem::path> GifPicker::PickCandidatesCached(size_t max_count) {
    std::vector<std::filesystem::path> out;
    if (max_count == 0 || files_.empty()) {
        return out;
    }
    auto first = NextGifCached();
    if (!first.has_value()) {
        return out;
    }
    out.push_back(std::move(*first));

    auto try_add = [&](const std::filesystem::path& p) {
        if (out.size() >= max_count) return;
        if (std::find(out.begin(), out.end(), p) == out.end()) {
            out.push_back(p);
        }
    };
    for (auto it = bag_.rbegin(); it != bag_.rend() && out.size() < max_count; ++it) {
        try_add(*it);
    }
    for (const auto& f : files_) {
        if (out.size() >= max_count) break;
        try_add(f);
    }
    return out;
}

void GifPicker::MarkPicked(const std::filesystem::path& chosen) {
    if (chosen.empty()) {
        return;
    }
    last_picked_ = chosen;
    auto it = std::find(bag_.begin(), bag_.end(), chosen);
    if (it != bag_.end()) {
        bag_.erase(it);
    }
}

std::optional<std::filesystem::path> GifPicker::NextGif() {
    Refresh();
    return NextGifCached();
}

}  // namespace core
