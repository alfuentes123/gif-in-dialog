#include "core/dialog_classifier.h"
#include "test_runner.h"

namespace {

core::DialogCandidate MakeBaseDialog() {
    core::DialogCandidate c;
    c.class_name = "#32770";
    c.title = "Confirm";
    c.process_name = "notepad.exe";
    c.rect = {500, 400, 880, 560};  // 380x160
    c.dpi_scale = 1.0;
    c.is_win32_dialog = true;
    c.has_owner = true;
    c.is_modal = true;
    c.button_labels = {"&Yes", "&No"};
    c.button_count = 2;
    return c;
}

}  // namespace

TEST_CASE(classifier_positive_confirmations_in_both_modes) {
    core::AppConfig all_cfg;
    all_cfg.detection_mode = core::DetectionMode::AllAlerts;

    core::AppConfig conf_cfg;
    conf_cfg.detection_mode = core::DetectionMode::ConfirmationsOnly;

    // 1. Explorer Delete File
    {
        auto d = MakeBaseDialog();
        d.process_name = "explorer.exe";
        d.title = "Delete File";
        d.button_labels = {"&Yes", "&No"};
        EXPECT_TRUE(core::ClassifyDialog(d, all_cfg).should_show);
        EXPECT_TRUE(core::ClassifyDialog(d, conf_cfg).should_show);
    }

    // 2. Explorer Confirm Save As (contains "confirm" so NOT rejected by "save as")
    {
        auto d = MakeBaseDialog();
        d.process_name = "explorer.exe";
        d.title = "Confirm Save As";
        d.button_labels = {"&Yes", "&No"};
        EXPECT_TRUE(core::ClassifyDialog(d, all_cfg).should_show);
        EXPECT_TRUE(core::ClassifyDialog(d, conf_cfg).should_show);
    }

    // 3. Replace or Skip Files TaskDialog
    {
        auto d = MakeBaseDialog();
        d.process_name = "explorer.exe";
        d.title = "Replace or Skip Files";
        d.rect = {400, 300, 860, 560};
        d.button_labels = {"Replace the file in the destination", "Skip this file", "Compare info for both files"};
        d.button_count = 3;
        EXPECT_TRUE(core::ClassifyDialog(d, all_cfg).should_show);
        EXPECT_TRUE(core::ClassifyDialog(d, conf_cfg).should_show);
    }

    // 4. Win11 Notepad XAML ContentDialog (UIA)
    {
        auto d = MakeBaseDialog();
        d.class_name = "Microsoft.UI.Content.PopupWindowSiteBridge";
        d.is_win32_dialog = false;
        d.is_uia_dialog = true;
        d.title = "Notepad";
        d.button_labels = {"Save", "Don't save", "Cancel"};
        d.button_count = 3;
        EXPECT_TRUE(core::ClassifyDialog(d, all_cfg).should_show);
        EXPECT_TRUE(core::ClassifyDialog(d, conf_cfg).should_show);
    }

    // 5. Chrome "Leave site?" prompt
    {
        auto d = MakeBaseDialog();
        d.process_name = "chrome.exe";
        d.class_name = "Chrome_WidgetWin_1";
        d.is_win32_dialog = false;
        d.is_uia_dialog = true;
        d.title = "Leave site?";
        d.button_labels = {"Leave", "Cancel"};
        d.button_count = 2;
        EXPECT_TRUE(core::ClassifyDialog(d, all_cfg).should_show);
        EXPECT_TRUE(core::ClassifyDialog(d, conf_cfg).should_show);
    }

    // 6. VS Code / Electron confirmation
    {
        auto d = MakeBaseDialog();
        d.process_name = "code.exe";
        d.title = "Visual Studio Code";
        d.button_labels = {"Save", "Don't Save", "Cancel"};
        d.button_count = 3;
        EXPECT_TRUE(core::ClassifyDialog(d, all_cfg).should_show);
        EXPECT_TRUE(core::ClassifyDialog(d, conf_cfg).should_show);
    }

    // 7. Retry / Cancel TaskDialog
    {
        auto d = MakeBaseDialog();
        d.title = "Connection Error";
        d.button_labels = {"&Retry", "Cancel"};
        d.button_count = 2;
        EXPECT_TRUE(core::ClassifyDialog(d, all_cfg).should_show);
        EXPECT_TRUE(core::ClassifyDialog(d, conf_cfg).should_show);
    }

    // 8. Title containing "open" in a confirmation sentence ("Delete open file?")
    {
        auto d = MakeBaseDialog();
        d.title = "Delete open file?";
        d.button_labels = {"Delete", "Cancel"};
        d.button_count = 2;
        EXPECT_TRUE(core::ClassifyDialog(d, all_cfg).should_show);
        EXPECT_TRUE(core::ClassifyDialog(d, conf_cfg).should_show);
    }
}

TEST_CASE(classifier_all_alerts_vs_confirmations_only) {
    core::AppConfig all_cfg;
    all_cfg.detection_mode = core::DetectionMode::AllAlerts;

    core::AppConfig conf_cfg;
    conf_cfg.detection_mode = core::DetectionMode::ConfirmationsOnly;

    // OK-only MessageBox
    auto ok_alert = MakeBaseDialog();
    ok_alert.title = "Notice";
    ok_alert.button_labels = {"OK"};
    ok_alert.button_count = 1;
    EXPECT_TRUE(core::ClassifyDialog(ok_alert, all_cfg).should_show);
    EXPECT_FALSE(core::ClassifyDialog(ok_alert, conf_cfg).should_show);

    // Close-only warning dialog
    auto warn = MakeBaseDialog();
    warn.title = "Warning";
    warn.button_labels = {"Close"};
    warn.button_count = 1;
    EXPECT_TRUE(core::ClassifyDialog(warn, all_cfg).should_show);
    EXPECT_FALSE(core::ClassifyDialog(warn, conf_cfg).should_show);
}

TEST_CASE(classifier_rejections_non_dialogs_and_exclusions) {
    core::AppConfig cfg;
    cfg.detection_mode = core::DetectionMode::AllAlerts;

    // 1. File Open dialog (child marker)
    {
        auto d = MakeBaseDialog();
        d.title = "Open";
        d.has_file_picker_child = true;
        EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);
    }

    // 2. Save As dialog (excluded title)
    {
        auto d = MakeBaseDialog();
        d.title = "Save As";
        d.button_labels = {"&Save", "Cancel"};
        EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);
    }

    // 3. File Properties (tabbed + suffix)
    {
        auto d = MakeBaseDialog();
        d.process_name = "explorer.exe";
        d.title = "notes.txt Properties";
        d.has_tab_control = true;
        d.button_labels = {"OK", "Cancel", "Apply"};
        d.button_count = 3;
        EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);
    }

    // 4. Find & Replace
    {
        auto d = MakeBaseDialog();
        d.title = "Find and Replace";
        d.has_multiline_or_many_inputs = true;
        EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);
    }

    // 5. Oversized main app window
    {
        auto d = MakeBaseDialog();
        d.rect = {100, 100, 1380, 900};  // 1280x800
        EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);
    }

    // 6. Tiny tooltip
    {
        auto d = MakeBaseDialog();
        d.rect = {100, 100, 180, 124};  // 80x24
        EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);
    }

    // 7. Splash screen with 0 buttons
    {
        auto d = MakeBaseDialog();
        d.button_labels.clear();
        d.button_count = 0;
        EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);
    }

    // 8. Cloaked UWP background window
    {
        auto d = MakeBaseDialog();
        d.is_cloaked = true;
        EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);
    }

    // 9. Minimized / Maximized
    {
        auto d = MakeBaseDialog();
        d.is_minimized_or_maximized = true;
        EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);
    }

    // 10. Tool window
    {
        auto d = MakeBaseDialog();
        d.is_tool_window = true;
        EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);
    }

    // 11. Excluded system host process
    {
        auto d = MakeBaseDialog();
        d.process_name = "SearchHost.exe";
        EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);
    }

    // 12. Our own overlay window class
    {
        auto d = MakeBaseDialog();
        d.class_name = "GifInDialogOverlayClass";
        EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);
    }

    // 13. Non-dialog app popup with too many buttons (>6)
    {
        auto d = MakeBaseDialog();
        d.button_labels = {"1", "2", "3", "4", "5", "6", "7"};
        d.button_count = 7;
        EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);
    }

    // 14. Paused config
    {
        auto d = MakeBaseDialog();
        core::AppConfig paused = cfg;
        paused.enabled = false;
        EXPECT_FALSE(core::ClassifyDialog(d, paused).should_show);
    }

    // 15. About Notepad (safe prefix exclusion) & exact Replace dialog
    {
        auto d = MakeBaseDialog();
        d.title = "About Notepad";
        d.button_labels = {"OK"};
        d.button_count = 1;
        EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);

        d.title = "Replace";
        EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);
    }
}

TEST_CASE(classifier_dpi_scaled_size_bounds) {
    core::AppConfig cfg;
    // 900x450 physical pixels at 1.5x DPI = 600x300 logical pixels -> fits under 820x620!
    auto d = MakeBaseDialog();
    d.rect = {200, 200, 1100, 650};
    d.dpi_scale = 1.5;
    EXPECT_TRUE(core::ClassifyDialog(d, cfg).should_show);

    // Same 900x450 at 1.0x DPI -> 900px > 820px max_dialog_width_px -> rejected!
    d.dpi_scale = 1.0;
    EXPECT_FALSE(core::ClassifyDialog(d, cfg).should_show);
}

TEST_CASE(classifier_unicode_ellipsis_mnemonics_and_normal_window_rejection) {
    EXPECT_EQ(core::NormalizeButtonLabel("Delete\xE2\x80\xA6"), std::string("delete"));
    EXPECT_EQ(core::NormalizeButtonLabel("&Save (&S)..."), std::string("save"));
    EXPECT_EQ(core::NormalizeButtonLabel("Yes(&Y)"), std::string("yes"));

    core::AppConfig conf_cfg;
    conf_cfg.detection_mode = core::DetectionMode::ConfirmationsOnly;
    auto d = MakeBaseDialog();
    d.button_labels = {"Delete\xE2\x80\xA6", "Cancel (&C)"};
    d.button_count = 2;
    EXPECT_TRUE(core::ClassifyDialog(d, conf_cfg).should_show);

    // Unowned, non-modal normal app window with 1 button must not match
    core::AppConfig all_cfg;
    all_cfg.detection_mode = core::DetectionMode::AllAlerts;
    core::DialogCandidate app_win;
    app_win.class_name = "MyAppMainWindow";
    app_win.title = "My Utility";
    app_win.process_name = "myutil.exe";
    app_win.rect = {100, 100, 700, 500};
    app_win.is_win32_dialog = false;
    app_win.is_uia_dialog = false;
    app_win.has_owner = false;
    app_win.is_modal = false;
    app_win.button_labels = {"Play"};
    app_win.button_count = 1;
    EXPECT_FALSE(core::ClassifyDialog(app_win, all_cfg).should_show);
}
