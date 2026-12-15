cmake_minimum_required(VERSION 3.28)
project(Library VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Scan module file sets and explicit importers only. Qt generates many plain
# C++ files for the QML cache that have no module dependencies.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# This binary kit includes the Wayland/Vulkan frame cleanup fix (QTBUG-150279).
file(GLOB reader_port CONFIGURE_DEPENDS ports/libmupdf/*)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    linux/qt.lock vcpkg.json vcpkg-configuration.json ${reader_port})
file(STRINGS linux/qt.lock qt_version LIMIT_COUNT 1)
find_package(Qt6 ${qt_version} EXACT CONFIG REQUIRED COMPONENTS Quick QuickControls2 Sql Concurrent ShaderTools DBus)
find_package(libzip CONFIG REQUIRED)
find_package(libmupdf CONFIG REQUIRED)
qt_standard_project_setup(REQUIRES 6.8)
include(GNUInstallDirs)

# KDE can select 22 px for a 24 px request, blurring the book spines.
# Check in the finished PNGs. Only artwork changes need the renderer.
set(library_icon_sizes 16 24 32 48 64 256)
add_executable(render-library-icon EXCLUDE_FROM_ALL tools/render-library-icon.cpp)
target_link_libraries(render-library-icon PRIVATE Qt6::Gui)
add_custom_target(icons
    COMMAND render-library-icon ${library_icon_sizes}
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    VERBATIM)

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
