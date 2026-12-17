cmake_minimum_required(VERSION 3.21)
project(spare VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)
find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(XKBCOMMON REQUIRED IMPORTED_TARGET xkbcommon)
find_program(WAYLAND_SCANNER NAMES wayland-scanner REQUIRED)

# Hyprland implements wlroots' virtual pointer and Wayland's virtual keyboard,
# which is how the browser's mouse and keys reach the spare monitor. The two
# small protocol descriptions are vendored, and wayland-scanner turns them into
# client code at build time.
set(WLR_PROTOCOLS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/wlr-protocols)
set(GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${GENERATED_DIR})

add_custom_command(
  OUTPUT ${GENERATED_DIR}/wlr-virtual-pointer-unstable-v1-client-protocol.h
         ${GENERATED_DIR}/wlr-virtual-pointer-unstable-v1-protocol.c
  COMMAND ${WAYLAND_SCANNER} client-header ${WLR_PROTOCOLS_DIR}/wlr-virtual-pointer-unstable-v1.xml
          ${GENERATED_DIR}/wlr-virtual-pointer-unstable-v1-client-protocol.h
  COMMAND ${WAYLAND_SCANNER} private-code ${WLR_PROTOCOLS_DIR}/wlr-virtual-pointer-unstable-v1.xml
          ${GENERATED_DIR}/wlr-virtual-pointer-unstable-v1-protocol.c
  DEPENDS ${WLR_PROTOCOLS_DIR}/wlr-virtual-pointer-unstable-v1.xml)

add_custom_command(
  OUTPUT ${GENERATED_DIR}/virtual-keyboard-unstable-v1-client-protocol.h
         ${GENERATED_DIR}/virtual-keyboard-unstable-v1-protocol.c
  COMMAND ${WAYLAND_SCANNER} client-header ${WLR_PROTOCOLS_DIR}/virtual-keyboard-unstable-v1.xml
          ${GENERATED_DIR}/virtual-keyboard-unstable-v1-client-protocol.h
  COMMAND ${WAYLAND_SCANNER} private-code ${WLR_PROTOCOLS_DIR}/virtual-keyboard-unstable-v1.xml
          ${GENERATED_DIR}/virtual-keyboard-unstable-v1-protocol.c
  DEPENDS ${WLR_PROTOCOLS_DIR}/virtual-keyboard-unstable-v1.xml)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB spare_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM spare_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
list(APPEND spare_sources
  ${GENERATED_DIR}/wlr-virtual-pointer-unstable-v1-protocol.c
  ${GENERATED_DIR}/virtual-keyboard-unstable-v1-protocol.c)

add_library(spare_core STATIC ${spare_sources})
target_include_directories(spare_core PUBLIC src ${GENERATED_DIR})
target_link_libraries(spare_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus
  PkgConfig::WAYLAND_CLIENT PkgConfig::XKBCOMMON)
target_compile_options(spare_core PUBLIC -Wall -Wextra)

add_executable(spare src/main.cpp src/resources.qrc)
target_link_libraries(spare PRIVATE spare_core)
# One source of truth for the version: CMakeLists.txt, and the tag matches it.
target_compile_definitions(spare PRIVATE SPARE_VERSION="${PROJECT_VERSION}")

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(spare_tests tests/spare_tests.cpp src/resources.qrc)
target_link_libraries(spare_tests PRIVATE spare_core Qt6::Test)
add_test(NAME spare_tests COMMAND spare_tests)
set_tests_properties(spare_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS spare RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/spare.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/spare.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/spare)
