# GIF in Dialog

A tiny Windows tray app that pops up a small random GIF next to confirmation and alert dialogs. It moves with the dialog and vanishes as soon as the dialog closes.

<img width="571" height="265" alt="Screenshot 2026-12-05 224228" src="https://github.com/user-attachments/assets/a8f57344-e322-4caf-bd4c-07c365a56de2" />

## Usage

1. Put `gif-in-dialog.exe` next to a `gifs/` folder (a couple of sample GIFs are included).
2. Run `gif-in-dialog.exe` — it sits quietly in the system tray.
3. Right-click the tray icon to try **Test GIF...**, pause/resume, switch detection modes, pick a GIF folder, edit config, or toggle **Start with Windows**.

Drop any `.gif` files (subfolders work too) into your GIF folder anytime; they shuffle without back-to-back repeats.

## Config & Flags

`config.ini` is created automatically beside the `.exe` (or in `%APPDATA%\GifInDialog\config.ini` if that folder is read-only) with comments covering size, placement, detection limits, and exclusions.

Run `gif-in-dialog.exe --help` for CLI flags (`--gifs`, `--config`, `--mode`, `--side`, `--max-size`, `--no-tray`, `--debug-log`).

## Building

Uses only built-in Windows APIs (CMake + C++17):

```powershell
# Windows (MSVC)
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

```bash
# Cross-compile from Linux (MinGW-w64)
cmake -S . -B build-win64 -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win64
```
