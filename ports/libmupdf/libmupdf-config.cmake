if(TARGET MuPDF::fitz)
    return()
endif()
include(CMakeFindDependencyMacro)
find_dependency(freetype CONFIG)
find_dependency(harfbuzz CONFIG)
find_dependency(JPEG)
find_dependency(OpenJPEG CONFIG)
find_dependency(unofficial-gumbo CONFIG)
find_dependency(unofficial-brotli CONFIG)
find_dependency(ZLIB)

get_filename_component(_prefix "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
add_library(MuPDF::fitz STATIC IMPORTED)
set_target_properties(MuPDF::fitz PROPERTIES
    IMPORTED_LOCATION "${_prefix}/lib/libmupdf.a"
    IMPORTED_LOCATION_DEBUG "${_prefix}/debug/lib/libmupdf.a"
    INTERFACE_INCLUDE_DIRECTORIES "${_prefix}/include")
set(_lib "${_prefix}/$<$<CONFIG:Debug>:debug/>lib")
target_link_libraries(MuPDF::fitz INTERFACE
    "${_lib}/libmupdf-third.a" "${_lib}/libjbig2dec$<$<CONFIG:Debug>:d>.a"
    freetype harfbuzz::harfbuzz JPEG::JPEG openjp2 unofficial::gumbo::gumbo
    unofficial::brotli::brotlidec unofficial::brotli::brotlienc ZLIB::ZLIB m)
unset(_lib)
unset(_prefix)
