add_library(library_core OBJECT catalog.cpp librarian.cpp curation.cpp coverimage.cpp booksources.cpp)
target_sources(library_core PUBLIC FILE_SET CXX_MODULES FILES epub.cppm)
set_source_files_properties(catalog.cpp covers.cpp curation.cpp PROPERTIES CXX_SCAN_FOR_MODULES ON)
target_include_directories(library_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(library_core PUBLIC Qt6::Sql Qt6::Gui Qt6::Network libzip::zip)
qt_add_resources(library_core schema PREFIX "/" FILES catalog.sql catalog-v2.sql)
qt_add_resources(library_core guidance PREFIX "/librarian"
    BASE "../resources/librarian" FILES ../resources/librarian/defaults.json)

qt_add_qml_module(library_motion STATIC
    URI Library.Motion
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Library/Motion"
    SOURCES wheelmotion.cpp wheelmotion.h)

add_library(library_shelf OBJECT shelf.cpp shelf.h covers.cpp covers.h booklookup.cpp booklookup.h)
target_link_libraries(library_shelf PUBLIC library_core library_motionplugin Qt6::Quick Qt6::QuickControls2 Qt6::Concurrent)
include(../resources/artwork.cmake)
qt_add_executable(library main.cpp)
target_sources(library PRIVATE FILE_SET CXX_MODULES FILES mcp.cppm)
set_source_files_properties(main.cpp PROPERTIES CXX_SCAN_FOR_MODULES ON)
qt_add_qml_module(library URI Library.App QML_FILES Main.qml ShelfHint.qml PopoverSurface.qml PopoverButton.qml ShelfPopover.qml PopoverFrame.qml ActionPopover.qml BookActions.qml BookSearch.qml Collections.qml CollectionPager.qml Bookshelf.qml NewBanner.qml WoodMaterial.qml WoodSurface.qml WoodButton.qml WindowEdges.qml)
target_link_libraries(library PRIVATE library_shelf library_core)
set_target_properties(library PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}"
    DEBUG_POSTFIX d)
include(../linux/install.cmake)
