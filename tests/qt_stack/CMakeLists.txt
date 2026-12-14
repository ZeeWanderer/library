qt_add_executable(shelf-probe main.cpp)
qt_add_qml_module(shelf-probe URI Library.Probe VERSION 1.0 QML_FILES Probe.qml)
target_link_libraries(shelf-probe PRIVATE Qt6::Quick Qt6::QuickControls2 Qt6::Sql libzip::zip)

# Exercise ZIP deflation with a synthetic, empty Calibre annotation list.
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/META-INF")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/META-INF/calibre_bookmarks.txt" "encoding=json+base64:W10=")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E tar cf sample.zip --format=zip META-INF/calibre_bookmarks.txt
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    COMMAND_ERROR_IS_FATAL ANY
)
add_test(NAME qt_stack COMMAND shelf-probe "${CMAKE_CURRENT_BINARY_DIR}/sample.zip")
set_tests_properties(qt_stack PROPERTIES TIMEOUT 15 ENVIRONMENT "QT_QPA_PLATFORM=wayland" LABELS "integration;graphics")

# Stage only with an explicit --component Probe. Keep this out of product installs.
include(GNUInstallDirs)
install(TARGETS shelf-probe RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        COMPONENT Probe EXCLUDE_FROM_ALL)
set(probe_options)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND probe_options INCLUDE_PLUGINS qwayland
        EXCLUDE_PLUGINS qxcb qsqlibase qsqlmimer qsqlmysql qsqloci qsqlodbc qsqlpsql
        EXCLUDE_PLUGIN_TYPES xcbglintegrations qmltooling)
endif()
qt_generate_deploy_qml_app_script(TARGET shelf-probe OUTPUT_SCRIPT deploy
    NO_TRANSLATIONS ${probe_options})
install(SCRIPT ${deploy} COMPONENT Probe EXCLUDE_FROM_ALL)
