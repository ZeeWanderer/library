cmake_minimum_required(VERSION 3.28)
project(Library VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Scan module file sets and explicit importers only. Qt generates many plain
# C++ files for the QML cache that have no module dependencies.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# This binary kit includes the Wayland/Vulkan frame cleanup fix (QTBUG-150279).
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS linux/qt.lock)
file(STRINGS linux/qt.lock qt_version LIMIT_COUNT 1)
find_package(Qt6 ${qt_version} EXACT CONFIG REQUIRED COMPONENTS Quick QuickControls2 Sql Concurrent ShaderTools DBus)
find_package(libzip CONFIG REQUIRED)
qt_standard_project_setup(REQUIRES 6.8)
include(GNUInstallDirs)

add_subdirectory(src)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests/qt_stack)
    add_subdirectory(tests/catalog)
    add_subdirectory(tests/shelf)
    add_subdirectory(tests/mcp)
    add_test(NAME linux_build COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/configure-linux"
        "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
endif()
