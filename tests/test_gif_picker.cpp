#include "core/gif_picker.h"
#include "test_runner.h"

#include <filesystem>
#include <fstream>
#include <set>
#include <string>

namespace {

void TouchFile(const std::filesystem::path& p) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    out << "GIF89a";
}

}  // namespace

TEST_CASE(gif_picker_scans_filters_and_shuffle_bag_no_repeats) {
    const auto root = std::filesystem::temp_directory_path() / "gif_in_dialog_picker_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    TouchFile(root / "a.gif");
    TouchFile(root / "b.GIF");
    TouchFile(root / "nested" / "c.gif");
    TouchFile(root / "ignore.png");
    TouchFile(root / "notes.txt");
    TouchFile(root / ".hidden.gif");

    core::GifPicker picker(42);
    picker.SetFolder(root);
    EXPECT_EQ(picker.Count(), static_cast<size_t>(3));

    // Verify all 3 items visited in first 3 draws, and no back-to-back repeat across 60 draws
    std::set<std::string> first_cycle;
    std::string prev;
    for (int i = 0; i < 60; ++i) {
        auto picked = picker.NextGif();
        EXPECT_TRUE(picked.has_value());
        const std::string cur = picked->filename().string();
        EXPECT_TRUE(cur == "a.gif" || cur == "b.GIF" || cur == "c.gif");
        if (i < 3) {
            first_cycle.insert(cur);
        }
        if (!prev.empty()) {
            EXPECT_TRUE(cur != prev);
        }
        prev = cur;
    }
    EXPECT_EQ(first_cycle.size(), static_cast<size_t>(3));

    // Add a new GIF dynamically and confirm NextGif picks up the updated folder count
    TouchFile(root / "d.gif");
    auto next = picker.NextGif();
    EXPECT_TRUE(next.has_value());
    EXPECT_EQ(picker.Count(), static_cast<size_t>(4));

    std::filesystem::remove_all(root, ec);
}

TEST_CASE(gif_picker_empty_and_single_gif_edge_cases) {
    const auto root = std::filesystem::temp_directory_path() / "gif_in_dialog_picker_empty";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root);

    core::GifPicker picker(7);
    picker.SetFolder(root);
    EXPECT_EQ(picker.Count(), static_cast<size_t>(0));
    EXPECT_FALSE(picker.NextGif().has_value());

    TouchFile(root / "solo.gif");
    auto one = picker.NextGif();
    EXPECT_TRUE(one.has_value());
    EXPECT_EQ(one->filename().string(), std::string("solo.gif"));
    auto two = picker.NextGif();
    EXPECT_TRUE(two.has_value());
    EXPECT_EQ(two->filename().string(), std::string("solo.gif"));

    std::filesystem::remove_all(root, ec);
}
