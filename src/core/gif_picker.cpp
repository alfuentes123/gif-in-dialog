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

void GifPicker::Refresh() {
    std::vector<std::filesystem::path> scanned;
    if (folder_.empty()) {
        files_.clear();
        bag_.clear();
        return;
    }

    std::error_code ec;
    if (!std::filesystem::exists(folder_, ec) || !std::filesystem::is_directory(folder_, ec)) {
        files_.clear();
        bag_.clear();
        return;
    }

    auto options = std::filesystem::directory_options::skip_permission_denied;
    std::filesystem::recursive_directory_iterator it(folder_, options, ec);
    std::filesystem::recursive_directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        const auto& entry = *it;
        if (IsHiddenDotfile(entry.path())) {
            if (entry.is_directory(ec)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (entry.is_regular_file(ec) && IsGifExtension(entry.path())) {
            scanned.push_back(entry.path());
        }
    }

    std::sort(scanned.begin(), scanned.end());
    if (scanned != files_) {
        files_ = std::move(scanned);
        bag_.clear();
    }
}

void GifPicker::RefillBag() {
    bag_ = files_;
    if (bag_.size() <= 1) {
        return;
    }
    std::shuffle(bag_.begin(), bag_.end(), rng_);
    // Note: NextGif pops from back(), so check bag_.back() against last_picked_
    if (!last_picked_.empty() && bag_.back() == last_picked_) {
        std::swap(bag_.front(), bag_.back());
    }
}

std::optional<std::filesystem::path> GifPicker::NextGif() {
    Refresh();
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

}  // namespace core
