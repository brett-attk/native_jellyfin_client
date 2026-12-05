include(FetchContent)
FetchContent_Declare(
  Catch2
  GIT_REPOSITORY https://github.com/catchorg/Catch2.git
  GIT_TAG v3.5.4
)
FetchContent_MakeAvailable(Catch2)

include(CTest)
include(Catch)

add_executable(jellyfin_unit_tests test_core.cpp test_logging.cpp test_crash_log.cpp)
target_link_libraries(jellyfin_unit_tests PRIVATE jellyfin_core Catch2::Catch2WithMain)
target_include_directories(jellyfin_unit_tests PRIVATE
  ${CMAKE_SOURCE_DIR}/src
  ${CMAKE_SOURCE_DIR}/tests
)
catch_discover_tests(jellyfin_unit_tests
  TEST_PREFIX "unit:"
  PROPERTIES LABELS "unit"
)

add_executable(jellyfin_integration_tests test_integration.cpp)
target_link_libraries(jellyfin_integration_tests PRIVATE jellyfin_core Catch2::Catch2WithMain)
target_include_directories(jellyfin_integration_tests PRIVATE
  ${CMAKE_SOURCE_DIR}/src
  ${CMAKE_SOURCE_DIR}/tests
)
# Integration tests hit the live Jellyfin server (defaults: phone/phone @ :8096).
catch_discover_tests(jellyfin_integration_tests
  TEST_PREFIX "integration:"
  PROPERTIES LABELS "integration"
  DISCOVERY_TIMEOUT 30
)

# Headless GTK layout tests (run under xvfb when no usable display).
add_executable(jellyfin_ui_tests
  test_ui_library.cpp
  ${CMAKE_SOURCE_DIR}/src/view/library_view.cpp
  ${CMAKE_SOURCE_DIR}/src/view/playback_bar.cpp
  ${CMAKE_SOURCE_DIR}/src/infra/image_loader.cpp
  ${CMAKE_SOURCE_DIR}/src/infra/ui_debug.cpp
)
target_link_libraries(jellyfin_ui_tests PRIVATE
  jellyfin_core
  Catch2::Catch2
  PkgConfig::GTKMM
)
target_include_directories(jellyfin_ui_tests PRIVATE
  ${CMAKE_SOURCE_DIR}/src
  ${CMAKE_SOURCE_DIR}/tests
)
target_compile_options(jellyfin_ui_tests PRIVATE -Wall -Wextra -Wpedantic)
# Prefer xvfb when available so discovery/execution work without a desktop session.
find_program(XVFB_RUN xvfb-run)
if(XVFB_RUN)
  set_property(TARGET jellyfin_ui_tests PROPERTY
    CROSSCOMPILING_EMULATOR "${XVFB_RUN};-a")
endif()
catch_discover_tests(jellyfin_ui_tests
  TEST_PREFIX "ui:"
  PROPERTIES
    LABELS "ui"
    ENVIRONMENT "GDK_BACKEND=x11"
  DISCOVERY_TIMEOUT 30
)
