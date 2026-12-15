# KDE launches the Release binaries published by Make in this checkout.
set(desktop_exec "${PROJECT_SOURCE_DIR}/bin/library")
string(REPLACE "%" "%%" desktop_exec "${desktop_exec}")
set(reader_exec "${desktop_exec}-reader")
set(shelf_icon "${PROJECT_SOURCE_DIR}/resources/icons/library/256.png")
set(reader_icon "${PROJECT_SOURCE_DIR}/resources/icons/library-reader.svg")

foreach(name IN ITEMS library library-reader)
    set(entry "${CMAKE_CURRENT_BINARY_DIR}/${name}.desktop")
    configure_file("${CMAKE_CURRENT_LIST_DIR}/${name}.desktop.in" "${entry}" @ONLY)
    install(FILES "${entry}" DESTINATION share/applications CONFIGURATIONS Release)
endforeach()
