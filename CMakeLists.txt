cmake_minimum_required(VERSION 3.16)
project(gif-in-dialog LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_library(gif_in_dialog_core STATIC
    src/core/config.cpp
    src/core/dialog_classifier.cpp
    src/core/placement.cpp
    src/core/gif_picker.cpp
    src/core/gif_compositor.cpp
)
target_include_directories(gif_in_dialog_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

if(MSVC)
    target_compile_options(gif_in_dialog_core PRIVATE /W4 /utf-8)
else()
    target_compile_options(gif_in_dialog_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

option(BUILD_TESTING "Build unit tests" ON)
if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
    enable_testing()
    add_executable(gif_in_dialog_tests
        tests/test_main.cpp
        tests/test_config.cpp
        tests/test_dialog_classifier.cpp
        tests/test_placement.cpp
        tests/test_gif_picker.cpp
        tests/test_gif_compositor.cpp
    )
    target_link_libraries(gif_in_dialog_tests PRIVATE gif_in_dialog_core)
    target_include_directories(gif_in_dialog_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    if(MSVC)
        target_compile_options(gif_in_dialog_tests PRIVATE /W4 /utf-8)
    else()
        target_compile_options(gif_in_dialog_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME gif_in_dialog_tests COMMAND gif_in_dialog_tests)
endif()

if(WIN32)
    add_executable(gif-in-dialog WIN32
        src/win/main.cpp
        src/win/win_utils.cpp
        src/win/wic_gif_loader.cpp
        src/win/gif_overlay.cpp
        src/win/dialog_watcher.cpp
        src/win/tray_app.cpp
        resources/app.rc
    )
    target_link_libraries(gif-in-dialog PRIVATE
        gif_in_dialog_core
        user32
        gdi32
        ole32
        oleaut32
        shell32
        dwmapi
        advapi32
        windowscodecs
        uuid
    )
    target_include_directories(gif-in-dialog PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(gif-in-dialog PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)

    if(MINGW)
        target_compile_options(gif_in_dialog_core PRIVATE
            $<$<NOT:$<CONFIG:Debug>>:-Os>
            -ffunction-sections
            -fdata-sections
        )
        target_compile_options(gif-in-dialog PRIVATE
            $<$<NOT:$<CONFIG:Debug>>:-Os>
            -ffunction-sections
            -fdata-sections
            -Wall
            -Wextra
        )
        target_link_options(gif-in-dialog PRIVATE
            -static
            -static-libgcc
            -static-libstdc++
            -mwindows
            -Wl,--gc-sections
            $<$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>:-s>
        )
    elseif(MSVC)
        target_compile_options(gif-in-dialog PRIVATE /W4 /utf-8)
        target_link_options(gif-in-dialog PRIVATE /SUBSYSTEM:WINDOWS /MANIFEST:NO)
    endif()
endif()
