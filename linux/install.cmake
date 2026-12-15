# Register the development build separately from the self-contained install.
set(desktop_exec "${PROJECT_SOURCE_DIR}/bin/library")
string(REPLACE "%" "%%" desktop_exec "${desktop_exec}")
set(reader_exec "${desktop_exec}-reader")
set(reader_icon "${PROJECT_SOURCE_DIR}/resources/icons/library-reader.svg")
configure_file("${CMAKE_CURRENT_LIST_DIR}/library.desktop.in"
    "${CMAKE_CURRENT_BINARY_DIR}/dev/library.desktop" @ONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/library-reader.desktop.in"
    "${CMAKE_CURRENT_BINARY_DIR}/dev/library-reader.desktop" @ONLY)

# Isolate the binary Qt distribution from other programs under the same prefix.
# Also guard direct cmake --install invocations. Skip the entire bundle,
# including the launcher and Qt deployment, for other configurations.
install(CODE [[
    if(NOT CMAKE_INSTALL_CONFIG_NAME STREQUAL "Release")
        message(STATUS "Skipping Library installation for ${CMAKE_INSTALL_CONFIG_NAME}. Use --config Release.")
        return()
    endif()
]])
set(bundle "lib/library")
install(TARGETS library library-render RUNTIME DESTINATION "${bundle}/bin")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/launcher")
file(CREATE_LINK "../${bundle}/bin/library"
    "${CMAKE_CURRENT_BINARY_DIR}/launcher/library" SYMBOLIC)
file(CREATE_LINK "library" "${CMAKE_CURRENT_BINARY_DIR}/launcher/library-reader" SYMBOLIC)
install(PROGRAMS "${CMAKE_CURRENT_BINARY_DIR}/launcher/library"
    "${CMAKE_CURRENT_BINARY_DIR}/launcher/library-reader" DESTINATION bin)
qt_generate_deploy_qml_app_script(TARGET library OUTPUT_SCRIPT deploy_library
    NO_TRANSLATIONS INCLUDE_PLUGINS qwayland
    EXCLUDE_PLUGINS qxcb qeglfs qlinuxfb qoffscreen qminimal qminimalegl qvkkhrdisplay
                    qsqlibase qsqlmimer qsqlmysql qsqloci qsqlodbc qsqlpsql
    EXCLUDE_PLUGIN_TYPES xcbglintegrations qmltooling)
install(CODE "
    function(deploy_library)
        set(CMAKE_INSTALL_PREFIX \"\${CMAKE_INSTALL_PREFIX}/${bundle}\")
        include(\"${deploy_library}\")
    endfunction()
    deploy_library()
    set(reader_icon library-reader)
    set(desktop_exec \"\${CMAKE_INSTALL_PREFIX}/bin/library\")
    string(REPLACE \"%\" \"%%\" desktop_exec \"\${desktop_exec}\")
    set(reader_exec \"\${desktop_exec}-reader\")
    configure_file(\"${CMAKE_CURRENT_LIST_DIR}/library.desktop.in\"
        \"${CMAKE_CURRENT_BINARY_DIR}/library.desktop\" @ONLY)
    configure_file(\"${CMAKE_CURRENT_LIST_DIR}/library-reader.desktop.in\"
        \"${CMAKE_CURRENT_BINARY_DIR}/library-reader.desktop\" @ONLY)
    file(INSTALL \"${CMAKE_CURRENT_BINARY_DIR}/library.desktop\"
        \"${CMAKE_CURRENT_BINARY_DIR}/library-reader.desktop\"
        DESTINATION \"\${CMAKE_INSTALL_PREFIX}/share/applications\")
")
foreach(size IN LISTS library_icon_sizes)
    install(FILES "${PROJECT_SOURCE_DIR}/resources/icons/library/${size}.png"
        DESTINATION "share/icons/hicolor/${size}x${size}/apps" RENAME library.png)
endforeach()
install(FILES "${reader_icon}" DESTINATION share/icons/hicolor/scalable/apps)
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION share/licenses/library)
install(FILES "${PROJECT_SOURCE_DIR}/resources/wood/credits.txt" DESTINATION share/licenses/library RENAME wood-credits.txt)

# Preserve the notices for the engine, embedded fonts and patterns, and
# the triplet libraries linked into the installed programs.
foreach(dep IN ITEMS libmupdf freetype harfbuzz brotli bzip2 gumbo jbig2dec
                     libjpeg-turbo libpng libspng openjpeg zlib libzip)
    install(FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/${dep}/copyright"
        DESTINATION "share/licenses/library/${dep}")
endforeach()
