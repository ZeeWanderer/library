find_package(Qt6 REQUIRED COMPONENTS Test GuiPrivate)
qt_add_executable(shelf-test main.cpp)
target_link_libraries(shelf-test PRIVATE library_shelf library_core Qt6::Test Qt6::GuiPrivate)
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
    target_link_libraries(concurrent-test PRIVATE library_shelf library_core Qt6::Test)
    add_dependencies(concurrent-test library)
    add_test(NAME concurrent COMMAND "${DBUS_RUN_SESSION}" -- $<TARGET_FILE:concurrent-test>
        "$<TARGET_FILE:library>" "${PROJECT_SOURCE_DIR}/src/Main.qml")
    set_tests_properties(concurrent PROPERTIES TIMEOUT 45 ENVIRONMENT "QT_QPA_PLATFORM=wayland" LABELS "integration;graphics")
endif()
