set(core_sources catalog.cpp librarian.cpp curation.cpp coverimage.cpp booksources.cpp epub.cpp)
add_library(library_core OBJECT ${core_sources})
target_sources(library_core PUBLIC FILE_SET CXX_MODULES FILES
    catalog.cppm coverimage.cppm booksources.cppm epub.cppm)
target_include_directories(library_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(library_core PUBLIC Qt6::Sql Qt6::Gui Qt6::Network libzip::zip)
qt_add_resources(library_core schema PREFIX "/" FILES catalog.sql catalog-v2.sql catalog-v3.sql)
qt_add_resources(library_core guidance PREFIX "/librarian"
    BASE "../resources/librarian" FILES ../resources/librarian/defaults.json)

qt_add_qml_module(library_motion STATIC
    URI Library.Motion
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Library/Motion"
    SOURCES wheelmotion.cpp wheelmotion.h)

add_library(library_shelf OBJECT shelf.cpp shelf.h desktopinstance.cpp desktopinstance.h
    readerlaunch.cpp readerlaunch.h covers.cpp covers.h booklookup.cpp booklookup.h)
qt_add_qml_module(library_reader STATIC
    URI Library.Reader
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Library/Reader"
    SOURCES reader.cpp reader.h readersurface.cpp readersurface.h
            readerindex.cpp readerprocess.cpp readerrenderer.cpp readerwire.h)
target_sources(library_reader PUBLIC FILE_SET CXX_MODULES FILES rendering.cppm)
# Scan native importers and the Qt units that include their headers.
# Target-wide scanning would include resource and cache sources too.
set_source_files_properties(
    ${core_sources}
    shelf.cpp desktopinstance.cpp readerlaunch.cpp covers.cpp booklookup.cpp
    reader.cpp readerindex.cpp readerprocess.cpp readerrenderer.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/library_reader_qmltyperegistrations.cpp"
    PROPERTIES CXX_SCAN_FOR_MODULES ON)
foreach(config IN LISTS CMAKE_CONFIGURATION_TYPES)
    set_source_files_properties(
        "${CMAKE_CURRENT_BINARY_DIR}/library_shelf_autogen/mocs_compilation_${config}.cpp"
        "${CMAKE_CURRENT_BINARY_DIR}/library_reader_autogen/mocs_compilation_${config}.cpp"
        PROPERTIES CXX_SCAN_FOR_MODULES ON)
endforeach()
target_link_libraries(library_reader PRIVATE library_core Qt6::Quick Qt6::Concurrent)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # The pinned Qt kit exposes Wayland shadow margins through QPA.
    find_package(Qt6GuiPrivate ${Qt6_VERSION} EXACT REQUIRED)
    target_link_libraries(library_reader PRIVATE Qt6::GuiPrivate)
    target_link_libraries(library_shelf PRIVATE Qt6::GuiPrivate)
endif()
# Keep the document engine in its own binary. The C++ linker supplies the
# runtime required by the static HarfBuzz dependency.
add_executable(library-render readerworker.c readerwire.h)
set_target_properties(library-render PROPERTIES AUTOMOC OFF AUTOUIC OFF LINKER_LANGUAGE CXX)
target_link_libraries(library-render PRIVATE MuPDF::fitz)
target_compile_definitions(library_reader PRIVATE LIBRARY_READER_WORKER="$<TARGET_FILE_NAME:library-render>")
add_dependencies(library_reader library-render)
target_link_libraries(library_shelf PUBLIC library_core library_motionplugin library_readerplugin Qt6::Quick Qt6::QuickControls2 Qt6::Concurrent Qt6::DBus)
include(../resources/artwork.cmake)
qt_add_executable(library main.cpp mcp.cpp)
target_sources(library PRIVATE FILE_SET CXX_MODULES FILES mcp.cppm)
set_source_files_properties(main.cpp mcp.cpp PROPERTIES CXX_SCAN_FOR_MODULES ON)
qt_add_qml_module(library URI Library.App QML_FILES Main.qml ShelfHint.qml PopoverSurface.qml PopoverButton.qml ShelfPopover.qml PopoverFrame.qml ActionPopover.qml BookActions.qml BookSearch.qml Collections.qml CollectionPager.qml Bookshelf.qml NewBanner.qml WoodMaterial.qml WoodSurface.qml WoodButton.qml WindowEdges.qml ReaderWindow.qml ReaderControls.qml ReaderThemes.qml)
target_link_libraries(library PRIVATE library_shelf library_core)
set_target_properties(library library-render PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${PROJECT_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${PROJECT_BINARY_DIR}/bin"
    DEBUG_POSTFIX d)
include(../linux/install.cmake)
