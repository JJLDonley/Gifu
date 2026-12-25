cmake_minimum_required(VERSION 3.24)
project(Gifu VERSION 0.3.0 LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(GIFU_SANITIZE "Build with ASan/UBSan (gcc/clang only)" OFF)
# Pre-release label appended to the version, e.g. "alpha.1" -> 0.2.0-alpha.1 (empty for
# a stable release). CI sets it from the tag (v0.2.0-alpha.1); the updater compares it.
set(GIFU_VERSION_LABEL "" CACHE STRING "Pre-release label (alpha.1, beta.2, ...); empty = stable")
if(GIFU_VERSION_LABEL)
    set(GIFU_VERSION_STRING "${PROJECT_VERSION}-${GIFU_VERSION_LABEL}")
else()
    set(GIFU_VERSION_STRING "${PROJECT_VERSION}")
endif()
option(GIFU_BUILD_TESTS "Build unit tests" ON)
option(GIFU_BUILD_LEELA "Build the bundled Leela engine (leela/, C++)" ON)

# Toolchains: GCC/Clang only (Linux gcc, MSYS2 UCRT64 gcc/clang, llvm-mingw cross).
if(MSVC)
    message(FATAL_ERROR "Gifu builds with GCC or Clang (Linux, MSYS2, llvm-mingw); MSVC is not supported.")
endif()

# ---------------------------------------------------------------------------
# Third party: downloaded into third_party/ on the first configure (pinned
# versions, SHA-256 checked; see cmake/Dependencies.cmake). raylib is built
# directly from its sources: no system GL dev packages needed (GLFW dlopens
# libGL / opengl32 at runtime).
# ---------------------------------------------------------------------------
include(cmake/Dependencies.cmake)
if(GIFU_BUILD_LEELA)
    add_subdirectory(leela leela-build)   # programs in <build>/leela, CMake files apart
endif()
set(RAYLIB_SRC ${CMAKE_SOURCE_DIR}/third_party/raylib/src)
add_library(raylib STATIC
    ${RAYLIB_SRC}/rcore.c
    ${RAYLIB_SRC}/rshapes.c
    ${RAYLIB_SRC}/rtextures.c
    ${RAYLIB_SRC}/rtext.c
    ${RAYLIB_SRC}/rmodels.c
    ${RAYLIB_SRC}/raudio.c
    ${RAYLIB_SRC}/rglfw.c)
target_include_directories(raylib SYSTEM PUBLIC ${RAYLIB_SRC})
target_include_directories(raylib PRIVATE ${RAYLIB_SRC}/external/glfw/include)
target_compile_definitions(raylib PUBLIC PLATFORM_DESKTOP GRAPHICS_API_OPENGL_33)
target_compile_options(raylib PRIVATE -w)
set_target_properties(raylib PROPERTIES C_STANDARD 99 C_EXTENSIONS ON)
if(WIN32)
    target_link_libraries(raylib PUBLIC winmm gdi32 user32 shell32 opengl32)
elseif(APPLE)
    # GLFW's Cocoa backend is Objective-C: rglfw.c pulls in the .m files.
    target_compile_definitions(raylib PRIVATE _GLFW_COCOA GL_SILENCE_DEPRECATION)
    set_source_files_properties(${RAYLIB_SRC}/rglfw.c PROPERTIES COMPILE_OPTIONS "-x;objective-c")
    target_link_libraries(raylib PUBLIC "-framework Cocoa" "-framework IOKit" "-framework CoreVideo" "-framework OpenGL" "-framework CoreFoundation" "-framework QuartzCore"
                          "-framework CoreAudio" "-framework AudioToolbox")   # (raudio.c: the board's sounds)
else()
    target_compile_definitions(raylib PRIVATE _GLFW_X11 _GNU_SOURCE)
    target_link_libraries(raylib PUBLIC X11 m dl pthread)
endif()

# Clay + yyjson, and our own builds of raylib's bundled stb_truetype, sinfl and sdefl
# (raylib compiles its copies static / exports sinflate and sdeflate: src/third_party_impl.c renames).
# Only those three headers are exposed: raylib's external/ also holds shims such as a
# Windows dirent.h that must not shadow the system headers.
file(COPY ${RAYLIB_SRC}/external/stb_truetype.h ${RAYLIB_SRC}/external/sinfl.h ${RAYLIB_SRC}/external/sdefl.h
     DESTINATION ${CMAKE_BINARY_DIR}/vendor_include)
add_library(third_party_misc STATIC
    third_party/yyjson/src/yyjson.c
    src/third_party_impl.c)
target_include_directories(third_party_misc SYSTEM PUBLIC
    third_party/clay
    third_party/yyjson/src
    ${CMAKE_BINARY_DIR}/vendor_include)   # stb_truetype.h, sinfl.h, sdefl.h (from raylib)
target_compile_options(third_party_misc PRIVATE -w)

# ---------------------------------------------------------------------------
# Warnings for our own code
# ---------------------------------------------------------------------------
function(gifu_warnings target)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Wno-missing-field-initializers
        -Wno-unused-parameter -Wstrict-prototypes -Wvla -Wimplicit-fallthrough)
    if(WIN32)
        target_compile_definitions(${target} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
    else()
        target_compile_definitions(${target} PRIVATE _GNU_SOURCE)
        if(GIFU_SANITIZE)
            target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(${target} PRIVATE -fsanitize=address,undefined)
        endif()
    endif()
endfunction()

# Windows: fully static binaries (no libgcc / libwinpthread / libc++ DLLs to ship).
if(WIN32)
    add_link_options(-static)
endif()

# ---------------------------------------------------------------------------
# gifu_core: everything that does not touch the window (unit-testable)
# ---------------------------------------------------------------------------
# The version the app reports and the updater compares (base/version.h).
configure_file(src/base/version.h.in ${CMAKE_BINARY_DIR}/generated/base/version_info.h @ONLY)

add_library(gifu_core STATIC
    src/base/arena.c
    src/base/str.c
    src/base/vec.c
    src/base/log.c
    src/base/console.c
    src/base/json.c
    src/base/sexpr.c
    src/base/kv.c
    src/base/zip.c
    src/base/codec.c
    src/base/image.c
    src/core/coord.c
    src/core/board.c
    src/core/game_tree.c
    src/core/sgf.c
    src/core/game_report.c
    src/core/game_review.c
    src/core/tsumego_frame.c
    src/core/estimate.c
    src/core/human_winrate.c
    src/core/profile.c
    src/core/style.c
    src/core/move_edit.c
    src/core/board_reader.c
    src/core/markup.c
    src/core/sgf_analysis.c
    src/engine/gtp_client.c
    src/engine/gtp_engine.c
    src/engine/kata_analysis.c
    src/engine/position.c
    src/engine/katago_engine.c
    src/engine/katago_tuning.c
    src/engine/katago_analyzer.c
    src/engine/katago_json_engine.c
    src/engine/katago_remote.c
    src/engine/game_job.c
    src/engine/http.c
    src/engine/rank_estimator.c
    src/engine/engine_profile.c
    src/engine/engine_probe.c
    src/app/commands.c
    src/app/keymap.c
    src/app/config.c
    src/app/i18n.c
    src/app/installer.c
    src/app/custom_engines.c
    src/app/board_sync.c
    src/app/app_sync.c
    src/app/update.c
    src/app/updater.c
    src/app/app_updates.c
    src/app/profile_builder.c
    src/app/review_job.c
    src/app/window_lines.c
    src/app/ai_style.c
    src/app/app_edit.c)
# The platform layer (src/platform/platform.h): portable parts plus one file per system.
target_sources(gifu_core PRIVATE src/platform/platform_common.c src/platform/line_channel.c src/platform/screen_capture.c
                                 src/platform/websocket_common.c)
if(WIN32)
    target_sources(gifu_core PRIVATE src/platform/platform_windows.c src/platform/websocket_windows.c)
elseif(APPLE)
    target_sources(gifu_core PRIVATE src/platform/platform_posix.c src/platform/platform_macos.c src/platform/websocket_posix.c)
else()
    target_sources(gifu_core PRIVATE src/platform/platform_posix.c src/platform/platform_linux.c src/platform/dbus_link.c
                                     src/platform/websocket_posix.c)
endif()
target_include_directories(gifu_core PUBLIC src ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(gifu_core PUBLIC third_party_misc)
if(WIN32)
    target_link_libraries(gifu_core PUBLIC shell32 ole32 uuid gdi32 user32 d3d11 dxgi dxguid winhttp)   # gdi32, d3d11, dxgi: screen capture; winhttp: the remote KataGo's WebSocket
elseif(APPLE)
    target_link_libraries(gifu_core PUBLIC m pthread iconv)   # screen capture and dialogs use system tools; iconv is its own library
    # posix_spawn_file_actions_addchdir_np: deprecated in macOS 26, but the replacement is missing before it.
    set_source_files_properties(src/platform/platform_posix.c PROPERTIES COMPILE_OPTIONS "-Wno-deprecated-declarations")
else()
    target_link_libraries(gifu_core PUBLIC m pthread X11 ${CMAKE_DL_LIBS})   # X11: screen capture; dl: libdbus-1 / libpipewire at run time
endif()
gifu_warnings(gifu_core)

# ---------------------------------------------------------------------------
# gifu: the desktop app
# ---------------------------------------------------------------------------
add_executable(gifu
    src/main.c
    src/app/app.c
    src/app/window_link.c
    src/app/headless.c
    src/ui/font_cache.c
    src/ui/theme.c
    src/ui/background.c
    src/ui/clay_render.c
    src/ui/ui.c
    src/ui/widgets.c
    src/ui/anim.c
    src/ui/icons.c
    src/ui/text_input.c
    src/ui/form.c
    src/ui/setup.c
    src/ui/custom_engines.c
    src/ui/update_dialog.c
    src/ui/console_dialog.c
    src/ui/estimate_panels.c
    src/ui/variation_tree.c
    src/ui/board_view.c
    src/ui/winrate_graph.c
    src/ui/panels.c
    src/ui/deep_report.c
    src/ui/review_report.c
    src/ui/theme_editor.c
    src/ui/text_edit.c
    src/ui/stone_anim.c
    src/ui/move_sound.c
    src/ui/sound.c
    src/ui/layout_model.c
    src/ui/layout_editor.c
    src/ui/layout_drag.c
    src/ui/area_select.c
    src/ui/markup_tools.c
    src/ui/layout.c)
target_link_libraries(gifu PRIVATE gifu_core raylib)
gifu_warnings(gifu)
if(WIN32)
    enable_language(RC)
    set(GIFU_ICON ${CMAKE_SOURCE_DIR}/packaging/windows/gifu.ico)
    configure_file(packaging/windows/gifu.rc.in ${CMAKE_BINARY_DIR}/generated/gifu.rc @ONLY)
    target_sources(gifu PRIVATE ${CMAKE_BINARY_DIR}/generated/gifu.rc)
    # windres does not report the icon as a dependency: rebuild when it changes.
    set_source_files_properties(${CMAKE_BINARY_DIR}/generated/gifu.rc PROPERTIES OBJECT_DEPENDS ${GIFU_ICON})
    target_link_libraries(gifu PRIVATE comdlg32)
    # GUI subsystem in Release (no console window), console in Debug for logs.
    target_link_options(gifu PRIVATE $<$<CONFIG:Release>:-mwindows>)
endif()

# Assets are loaded from <exe_dir>/assets, so mirror them next to the binary
# on every build (not only when the executable relinks).
add_custom_target(gifu_assets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            ${CMAKE_SOURCE_DIR}/assets $<TARGET_FILE_DIR:gifu>/assets
    COMMENT "Syncing assets")
add_dependencies(gifu gifu_assets)

# ---------------------------------------------------------------------------
# Install / packaging (cmake --install <build> --prefix <dir>; see tools/package.py)
# ---------------------------------------------------------------------------
install(TARGETS gifu RUNTIME DESTINATION .)
install(DIRECTORY assets/ DESTINATION assets)
install(FILES LICENSE README.md THIRD_PARTY_NOTICES.md DESTINATION .)
if(NOT WIN32)
    # Desktop entry + icon: copy to ~/.local/share/applications and
    # ~/.local/share/icons/hicolor/256x256/apps (see README).
    install(FILES packaging/linux/gifu.desktop DESTINATION share/applications)
    install(FILES assets/icons/gifu.png DESTINATION share/icons/hicolor/256x256/apps)
endif()
install(FILES third_party/raylib/LICENSE DESTINATION licenses RENAME raylib-LICENSE.txt)
install(FILES third_party/clay/LICENSE.md DESTINATION licenses RENAME clay-LICENSE.md)
install(FILES third_party/yyjson/LICENSE DESTINATION licenses RENAME yyjson-LICENSE.txt)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
# The unit tests live outside the public repository: built when tests/ is present.
if(GIFU_BUILD_TESTS AND EXISTS ${CMAKE_SOURCE_DIR}/tests/test_main.c)
    enable_testing()
    # Tests read assets from the source tree. When cross-compiling from WSL the
    # Windows binaries need the drive path (/mnt/c/x -> C:/x).
    set(GIFU_TEST_SOURCE_DIR ${CMAKE_SOURCE_DIR})
    set(GIFU_TEST_OUTPUT_DIR ${CMAKE_BINARY_DIR}/test-output)   # scratch files: inside this build folder
    if(CMAKE_CROSSCOMPILING AND WIN32 AND CMAKE_SOURCE_DIR MATCHES "^/mnt/([a-z])/(.*)$")
        string(TOUPPER ${CMAKE_MATCH_1} drive)
        set(GIFU_TEST_SOURCE_DIR "${drive}:/${CMAKE_MATCH_2}")
    endif()
    if(CMAKE_CROSSCOMPILING AND WIN32 AND GIFU_TEST_OUTPUT_DIR MATCHES "^/mnt/([a-z])/(.*)$")
        string(TOUPPER ${CMAKE_MATCH_1} drive)
        set(GIFU_TEST_OUTPUT_DIR "${drive}:/${CMAKE_MATCH_2}")
    endif()
    add_executable(gifu_tests
        tests/test_main.c
        tests/test_str.c
        tests/test_board.c
        tests/test_sgf.c
        tests/test_analysis.c
        tests/test_data.c
        tests/test_installer.c
        tests/test_custom_engines.c
        tests/test_theme.c
        tests/test_layout.c
        tests/test_interop.c
        tests/test_text_edit.c
    tests/test_image.c
    tests/test_board_reader.c
    tests/test_stone_anim.c
    tests/test_move_sound.c
    tests/test_markup.c
    tests/test_update.c
    tests/test_estimate.c
    tests/test_profile.c
    tests/test_style.c
    tests/test_review.c
    tests/test_remote.c
    tests/test_window_link.c
    tests/test_platform.c
    tests/test_move_edit.c
        src/ui/theme.c
        src/ui/layout_model.c
        src/ui/stone_anim.c
        src/ui/move_sound.c
        src/ui/text_edit.c)   # pure data code: needs raylib's Color type, not the library
    # Screen capture over D-Bus (KWin, portal) against fake services: Linux only.
    if(UNIX AND NOT APPLE)
        target_sources(gifu_tests PRIVATE tests/test_capture_linux.c)
    else()
        target_sources(gifu_tests PRIVATE tests/test_capture_none.c)
    endif()
    target_link_libraries(gifu_tests PRIVATE gifu_core)
    target_include_directories(gifu_tests PRIVATE third_party/raylib/src)
    target_compile_definitions(gifu_tests PRIVATE GIFU_SOURCE_DIR="${GIFU_TEST_SOURCE_DIR}" GIFU_TEST_OUTPUT_DIR="${GIFU_TEST_OUTPUT_DIR}")
    gifu_warnings(gifu_tests)
    add_test(NAME unit COMMAND gifu_tests)

    add_executable(gifu_engine_test tests/engine_smoke.c)
    target_link_libraries(gifu_engine_test PRIVATE gifu_core)
    target_compile_definitions(gifu_engine_test PRIVATE GIFU_SOURCE_DIR="${GIFU_TEST_SOURCE_DIR}")
    gifu_warnings(gifu_engine_test)
    add_test(NAME engine_smoke COMMAND gifu_engine_test)
    set_tests_properties(engine_smoke PROPERTIES LABELS engine TIMEOUT 1000)

    # Headless batch analysis of a small game through the KataGo JSON engine.
    add_test(NAME headless_analyze
             COMMAND gifu --analyze ${GIFU_TEST_SOURCE_DIR}/tests/data/sample_cjk.sgf
                     --out ${CMAKE_BINARY_DIR}/analyzed --set analysis.game_visits=20)
    set_tests_properties(headless_analyze PROPERTIES LABELS engine TIMEOUT 1000 PASS_REGULAR_EXPRESSION "DONE: 1 game")
endif()
