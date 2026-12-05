# Native Linux Jellyfin Client — GTK3 + libmpv (C++20).
# Binary/target: jellyfin-cpp; also jellyfin_core, jellyfin_player, tests/.
cmake_minimum_required(VERSION 3.16)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" JF_VERSION_FILE)
string(STRIP "${JF_VERSION_FILE}" JF_VERSION_FILE)
project(jellyfin-cpp VERSION ${JF_VERSION_FILE} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTKMM REQUIRED IMPORTED_TARGET gtkmm-3.0)
pkg_check_modules(GLIB REQUIRED IMPORTED_TARGET glib-2.0)
pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
# Optional: lets the player volume control the system output (PulseAudio or
# PipeWire). Without it the slider falls back to mpv's own volume.
pkg_check_modules(PULSE IMPORTED_TARGET libpulse)
find_package(nlohmann_json 3.2.0 REQUIRED)
find_package(X11 REQUIRED)

# spdlog: prefer the system package; fall back to a pinned fetch.
find_package(spdlog 1.10 CONFIG QUIET)
if(NOT spdlog_FOUND)
  include(FetchContent)
  FetchContent_Declare(
    spdlog
    GIT_REPOSITORY https://github.com/gabime/spdlog.git
    GIT_TAG v1.15.3
  )
  set(SPDLOG_BUILD_PIC ON CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(spdlog)
endif()

add_library(jellyfin_core STATIC
  src/infra/paths.cpp
  src/infra/logging.cpp
  src/infra/crash_log.cpp
  src/model/settings.cpp
  src/model/session_store.cpp
  src/discovery/lan_discovery.cpp
  src/jellyfin/auth.cpp
  src/jellyfin/client.cpp
  src/jellyfin/parse.cpp
)
target_include_directories(jellyfin_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(jellyfin_core PUBLIC
  nlohmann_json::nlohmann_json
  PkgConfig::CURL
  PkgConfig::GLIB
)
# Private: logging.hpp does not expose spdlog to the rest of the code.
target_link_libraries(jellyfin_core PRIVATE spdlog::spdlog)
target_compile_definitions(jellyfin_core PUBLIC JF_CPP_VERSION="${PROJECT_VERSION}")
target_compile_options(jellyfin_core PRIVATE -Wall -Wextra -Wpedantic)

add_library(jellyfin_player STATIC
  src/infra/mpv_player.cpp
  src/infra/system_volume.cpp
)
target_include_directories(jellyfin_player PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(jellyfin_player PUBLIC jellyfin_core PkgConfig::MPV)
if(PULSE_FOUND)
  target_link_libraries(jellyfin_player PRIVATE PkgConfig::PULSE)
  target_compile_definitions(jellyfin_player PRIVATE JF_HAVE_PULSE=1)
else()
  message(STATUS "libpulse not found: player volume will not follow system volume")
endif()
target_compile_options(jellyfin_player PRIVATE -Wall -Wextra -Wpedantic)

add_executable(jellyfin-cpp
  src/main.cpp
  src/app.cpp
  src/presenter/main_presenter.cpp
  src/view/main_window.cpp
  src/view/connect_dialog.cpp
  src/view/library_view.cpp
  src/view/detail_view.cpp
  src/view/playback_bar.cpp
  src/view/dialogs.cpp
  src/infra/theme.cpp
  src/infra/app_icon.cpp
  src/infra/image_loader.cpp
  src/infra/ui_debug.cpp
)
target_include_directories(jellyfin-cpp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(jellyfin-cpp PRIVATE
  jellyfin_core
  jellyfin_player
  PkgConfig::GTKMM
  X11::X11
)
target_compile_definitions(jellyfin-cpp PRIVATE
  JF_CPP_VERSION="${PROJECT_VERSION}"
  JF_CPP_ICON_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data/icons"
)
target_compile_options(jellyfin-cpp PRIVATE -Wall -Wextra -Wpedantic)
# Export symbols so crash backtraces in app.log carry function names.
target_link_options(jellyfin-cpp PRIVATE -rdynamic)

install(TARGETS jellyfin-cpp RUNTIME DESTINATION bin)

include(GNUInstallDirs)
foreach(size IN ITEMS 32 48 64 128 256)
  install(FILES data/icons/jellyfin-cpp-${size}.png
          DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps
          RENAME jellyfin-cpp.png
          OPTIONAL)
endforeach()
install(FILES data/icons/jellyfin-cpp.png
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/512x512/apps
        RENAME jellyfin-cpp.png
        OPTIONAL)
configure_file(data/jellyfin-cpp.desktop.in
               ${CMAKE_CURRENT_BINARY_DIR}/jellyfin-cpp.desktop @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/jellyfin-cpp.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)

enable_testing()
add_subdirectory(tests)
