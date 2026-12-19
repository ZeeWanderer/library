find_package(Qt6 REQUIRED COMPONENTS Test GuiPrivate)
set_source_files_properties(main.cpp chooser.cpp concurrent.cpp engine.cpp PROPERTIES CXX_SCAN_FOR_MODULES ON)
qt_add_executable(shelf-test main.cpp)
target_link_libraries(shelf-test PRIVATE library_shelf library_reader library_core Qt6::Test Qt6::GuiPrivate)
add_test(NAME shelf COMMAND shelf-test "${PROJECT_SOURCE_DIR}/src/Main.qml")
# Allow for the complete set of catalog writes, reader checks and Wayland
# captures on slower storage. QtTest still times each interaction separately.
set_tests_properties(shelf PROPERTIES TIMEOUT 90 ENVIRONMENT "QT_QPA_PLATFORM=wayland" LABELS "integration;graphics")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(DBUS_RUN_SESSION dbus-run-session REQUIRED)
    qt_add_executable(chooser-test chooser.cpp)
    target_link_libraries(chooser-test PRIVATE library_shelf library_core Qt6::Test)
    add_test(NAME chooser COMMAND "${DBUS_RUN_SESSION}" -- $<TARGET_FILE:chooser-test>)

    qt_add_executable(concurrent-test concurrent.cpp)
    target_link_libraries(concurrent-test PRIVATE library_shelf library_reader library_core Qt6::Test)
    add_dependencies(concurrent-test library)
    qt_add_executable(engine-test engine.cpp)
    target_link_libraries(engine-test PRIVATE library_reader library_core Qt6::Quick Qt6::Test)
    add_test(NAME reader_engine COMMAND engine-test)
    set_tests_properties(reader_engine PROPERTIES TIMEOUT 30)

    # Test the same sibling-worker discovery used by the launcher and install.
    set_target_properties(shelf-test concurrent-test engine-test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${PROJECT_BINARY_DIR}/bin"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${PROJECT_BINARY_DIR}/bin"
        DEBUG_POSTFIX d)
    add_test(NAME concurrent COMMAND "${DBUS_RUN_SESSION}" -- $<TARGET_FILE:concurrent-test>
        "$<TARGET_FILE:library>" "${PROJECT_SOURCE_DIR}/src/Main.qml")
    set_tests_properties(concurrent PROPERTIES TIMEOUT 45 ENVIRONMENT "QT_QPA_PLATFORM=wayland" LABELS "integration;graphics")
endif()
