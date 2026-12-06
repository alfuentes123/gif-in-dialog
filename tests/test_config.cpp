#include "core/config.h"
#include "test_runner.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

TEST_CASE(config_defaults_small_right_side) {
    core::AppConfig cfg;
    EXPECT_EQ(cfg.gif_folder, std::string("gifs"));
    EXPECT_TRUE(cfg.detection_mode == core::DetectionMode::AllAlerts);
    EXPECT_TRUE(cfg.enabled);
    EXPECT_TRUE(cfg.preferred_side == core::PreferredSide::Right);
    EXPECT_EQ(cfg.gap_px, 10);
    EXPECT_EQ(cfg.min_gif_size_px, 48);
    EXPECT_EQ(cfg.max_gif_size_px, 128);
    EXPECT_TRUE(cfg.match_dialog_height);
    EXPECT_FALSE(cfg.exclude_processes.empty());
    EXPECT_FALSE(cfg.exclude_titles.empty());
}

TEST_CASE(config_ini_roundtrip_and_comments) {
    core::AppConfig orig;
    orig.gif_folder = "C:\\Users\\Alice\\My Gifs";
    orig.detection_mode = core::DetectionMode::ConfirmationsOnly;
    orig.enabled = false;
    orig.preferred_side = core::PreferredSide::Left;
    orig.gap_px = 16;
    orig.min_gif_size_px = 56;
    orig.max_gif_size_px = 140;
    orig.match_dialog_height = false;
    orig.exclude_processes = {"foo.exe", "bar.exe"};
    orig.exclude_titles = {"open", "save as"};

    const std::string ini = core::SerializeConfigIni(orig);
    core::AppConfig parsed;
    EXPECT_TRUE(core::ParseConfigIni(ini, parsed));

    EXPECT_EQ(parsed.gif_folder, orig.gif_folder);
    EXPECT_TRUE(parsed.detection_mode == orig.detection_mode);
    EXPECT_EQ(parsed.enabled, orig.enabled);
    EXPECT_TRUE(parsed.preferred_side == orig.preferred_side);
    EXPECT_EQ(parsed.gap_px, orig.gap_px);
    EXPECT_EQ(parsed.min_gif_size_px, orig.min_gif_size_px);
    EXPECT_EQ(parsed.max_gif_size_px, orig.max_gif_size_px);
    EXPECT_EQ(parsed.match_dialog_height, orig.match_dialog_height);
    EXPECT_EQ(parsed.exclude_processes.size(), static_cast<size_t>(2));
    EXPECT_EQ(parsed.exclude_titles.size(), static_cast<size_t>(2));

    // Also test inline comments, BOM, quotes, and clamping
    const std::string messy =
        "\xEF\xBB\xBF"
        "; leading comment\n"
        "[general]\n"
        "gif_folder = \"D:\\Reaction Gifs\" # trailing comment\n"
        "detection_mode = all_alerts\n"
        "enabled = yes\n"
        "[display]\n"
        "preferred_side = auto\n"
        "min_gif_size_px = 180\n"
        "max_gif_size_px = 96\n";
    core::AppConfig messy_cfg;
    EXPECT_TRUE(core::ParseConfigIni(messy, messy_cfg));
    EXPECT_EQ(messy_cfg.gif_folder, std::string("D:\\Reaction Gifs"));
    EXPECT_TRUE(messy_cfg.detection_mode == core::DetectionMode::AllAlerts);
    EXPECT_TRUE(messy_cfg.preferred_side == core::PreferredSide::Auto);
    EXPECT_EQ(messy_cfg.min_gif_size_px, 96);  // clamped to max_gif_size_px
    EXPECT_EQ(messy_cfg.max_gif_size_px, 96);
}

TEST_CASE(config_cli_overrides) {
    const std::vector<std::string> args = {
        "gif-in-dialog.exe",
        "--gifs", "E:\\Funny",
        "--mode", "confirmations_only",
        "--side", "left",
        "--max-size", "110",
        "--no-tray",
        "--debug-log", "C:\\temp\\gif-in-dialog.log",
        "--config", "C:\\temp\\custom.ini",
    };
    const core::CliOptions cli = core::ParseCliArgs(args);
    EXPECT_EQ(cli.config_path, std::string("C:\\temp\\custom.ini"));
    EXPECT_TRUE(cli.has_gif_folder);
    EXPECT_EQ(cli.gif_folder, std::string("E:\\Funny"));
    EXPECT_TRUE(cli.has_mode);
    EXPECT_TRUE(cli.mode == core::DetectionMode::ConfirmationsOnly);
    EXPECT_TRUE(cli.has_side);
    EXPECT_TRUE(cli.side == core::PreferredSide::Left);
    EXPECT_TRUE(cli.has_max_size);
    EXPECT_EQ(cli.max_size, 110);
    EXPECT_TRUE(cli.no_tray);
    EXPECT_EQ(cli.debug_log, std::string("C:\\temp\\gif-in-dialog.log"));

    core::AppConfig cfg;
    core::ApplyCliOverrides(cfg, cli);
    EXPECT_EQ(cfg.gif_folder, std::string("E:\\Funny"));
    EXPECT_TRUE(cfg.detection_mode == core::DetectionMode::ConfirmationsOnly);
    EXPECT_TRUE(cfg.preferred_side == core::PreferredSide::Left);
    EXPECT_EQ(cfg.max_gif_size_px, 110);
    EXPECT_TRUE(cfg.no_tray);
    EXPECT_EQ(cfg.debug_log_path, std::string("C:\\temp\\gif-in-dialog.log"));
}

TEST_CASE(config_save_and_load_file) {
    const auto tmp = std::filesystem::temp_directory_path() / "gif_in_dialog_test_cfg.ini";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);

    core::AppConfig cfg;
    cfg.max_gif_size_px = 96;
    cfg.gap_px = 14;
    EXPECT_TRUE(core::SaveConfigFile(tmp, cfg));

    core::AppConfig loaded;
    EXPECT_TRUE(core::LoadConfigFile(tmp, loaded));
    EXPECT_EQ(loaded.max_gif_size_px, 96);
    EXPECT_EQ(loaded.gap_px, 14);

    std::filesystem::remove(tmp, ec);
}

TEST_CASE(config_quotes_hash_semicolon_and_csv_commas) {
    core::AppConfig orig;
    orig.gif_folder = "C:\\Users\\Alice\\GIFs #1 ; Reactions";
    orig.exclude_titles = {"save, exit", "note #2", "plain"};

    const std::string ini = core::SerializeConfigIni(orig);
    core::AppConfig parsed;
    EXPECT_TRUE(core::ParseConfigIni(ini, parsed));

    EXPECT_EQ(parsed.gif_folder, orig.gif_folder);
    EXPECT_EQ(parsed.exclude_titles.size(), static_cast<size_t>(3));
    EXPECT_EQ(parsed.exclude_titles[0], std::string("save, exit"));
    EXPECT_EQ(parsed.exclude_titles[1], std::string("note #2"));
    EXPECT_EQ(parsed.exclude_titles[2], std::string("plain"));
}

TEST_CASE(config_empty_and_whitespace_return_false_comments_return_true) {
    core::AppConfig cfg;
    EXPECT_FALSE(core::ParseConfigIni("", cfg));
    EXPECT_FALSE(core::ParseConfigIni("   \r\n\t \n", cfg));
    EXPECT_FALSE(core::ParseConfigIni("\xEF\xBB\xBF\r\n", cfg));
    EXPECT_TRUE(core::ParseConfigIni("# intentionally default\n", cfg));

    const auto tmp = std::filesystem::temp_directory_path() / "gif_in_dialog_test_empty.ini";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    }
    EXPECT_FALSE(core::LoadConfigFile(tmp, cfg));
    std::filesystem::remove(tmp, ec);
}
