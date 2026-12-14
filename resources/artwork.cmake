# Keep the paths beneath qrc:/resources/ identical to the source tree.
# Fixed radii and slice widths are in logical points in the SVG view boxes.
set(artwork
    icons/library-reader.svg
    book/binding.svg book/shadow.svg
    book/selection-checkmark.svg book/selection-checkmark-fine.svg
    book/new-banner.svg book/new-banner-fine.svg
    wood/apple-panel.png wood/apple-plank.png wood/japanese-cedar.png
    wood/cherry.png wood/maple-detail.png wood/credits.txt
    toolbar/button.svg toolbar/button-pressed.svg toolbar/search-button.svg
    toolbar/search-clear.svg toolbar/search-field.svg toolbar/search-magnifier.svg
    popover/list-frame.svg popover/divider.svg)
list(TRANSFORM artwork PREPEND "${CMAKE_CURRENT_LIST_DIR}/")

qt_add_resources(library_shelf artwork PREFIX "/resources"
    BASE "${CMAKE_CURRENT_LIST_DIR}" FILES ${artwork})
qt_add_shaders(library_shelf cabinet PREFIX "/resources"
    BASE "${CMAKE_CURRENT_LIST_DIR}" GLSL "300 es,330"
    FILES "${CMAKE_CURRENT_LIST_DIR}/wood/cabinet.frag"
          "${CMAKE_CURRENT_LIST_DIR}/reader/page-turn.frag")
