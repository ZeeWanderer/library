# Register the development build separately from the self-contained install.
set(desktop_exec "${PROJECT_SOURCE_DIR}/bin/library")
string(REPLACE "%" "%%" desktop_exec "${desktop_exec}")
set(desktop_icon "${PROJECT_SOURCE_DIR}/resources/icons/library.svg")
configure_file("${CMAKE_CURRENT_LIST_DIR}/library.desktop.in"
    "${CMAKE_CURRENT_BINARY_DIR}/dev/library.desktop" @ONLY)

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
install(TARGETS library RUNTIME DESTINATION "${bundle}/bin")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/launcher")
file(CREATE_LINK "../${bundle}/bin/library"
    "${CMAKE_CURRENT_BINARY_DIR}/launcher/library" SYMBOLIC)
install(PROGRAMS "${CMAKE_CURRENT_BINARY_DIR}/launcher/library" DESTINATION bin)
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
    set(desktop_icon library)
    set(desktop_exec \"\${CMAKE_INSTALL_PREFIX}/bin/library\")
    string(REPLACE \"%\" \"%%\" desktop_exec \"\${desktop_exec}\")
    configure_file(\"${CMAKE_CURRENT_LIST_DIR}/library.desktop.in\"
        \"${CMAKE_CURRENT_BINARY_DIR}/library.desktop\" @ONLY)
    file(INSTALL \"${CMAKE_CURRENT_BINARY_DIR}/library.desktop\"
        DESTINATION \"\${CMAKE_INSTALL_PREFIX}/share/applications\")
")
install(FILES "${desktop_icon}" DESTINATION share/icons/hicolor/scalable/apps)
install(FILES "${PROJECT_SOURCE_DIR}/resources/wood/credits.txt" DESTINATION share/licenses/library RENAME wood-credits.txt)
