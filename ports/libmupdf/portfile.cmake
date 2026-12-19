# Artifex's full source release includes its patched, namespaced Little CMS.
vcpkg_check_linkage(ONLY_STATIC_LIBRARY)
vcpkg_download_distfile(archive
    URLS "https://mupdf.com/downloads/archive/mupdf-${VERSION}-source.tar.gz"
    FILENAME "mupdf-${VERSION}-source.tar.gz"
    SHA512 525f1fb4e1a6f0e3c333fadfa4dc96ea68fd4b4fe69d667cda2247146bdbd9a3a2b0b4e550c7f773a5901523d52044b6da4bd6e0b9597e92bf87b9823d0407c0)
vcpkg_extract_source_archive(source ARCHIVE "${archive}" PATCHES xml-utf8.patch)
vcpkg_cmake_get_vars(variables)
include("${variables}")
find_program(make NAMES gmake make REQUIRED)

# Let the upstream Makefile embed fonts and hyph-all.zip. Resolve the
# ordinary dependencies through the triplet, even on hosts with their own
# FreeType, HarfBuzz or OpenJPEG development files.
set(headers "${CURRENT_INSTALLED_DIR}/include")
file(GLOB jpeg_headers LIST_DIRECTORIES true "${headers}/openjpeg-*")
list(GET jpeg_headers 0 openjpeg)
set(flags "-fPIC -I'${headers}' -I'${headers}/harfbuzz' -I'${openjpeg}'")
string(APPEND flags " -DFZ_ENABLE_MD=0 -DFZ_ENABLE_ODT_OUTPUT=0")
string(APPEND flags " -DFZ_ENABLE_HYPHEN=1 -DFZ_ENABLE_HYPHEN_ALL=1 -DFZ_ENABLE_ICC=1")
foreach(config IN ITEMS release debug)
    if(VCPKG_BUILD_TYPE AND NOT VCPKG_BUILD_TYPE STREQUAL config)
        continue()
    endif()
    set(libdir lib)
    if(config STREQUAL "debug")
        set(libdir debug/lib)
    endif()
    vcpkg_execute_required_process(
        COMMAND "${make}" "-j${VCPKG_CONCURRENCY}" libs "build=${config}" "OUT=build/${config}"
            "CC=${VCPKG_DETECTED_CMAKE_C_COMPILER}" "XCFLAGS=${flags}"
            USE_SYSTEM_LIBS=yes USE_SYSTEM_LCMS2=no USE_CMARK_GFM=no
            mujs=no extract=no HAVE_LIBCRYPTO=no
            SYS_HARFBUZZ_CFLAGS= SYS_FREETYPE_CFLAGS= SYS_OPENJPEG_CFLAGS=
            SYS_BROTLI_CFLAGS= SYS_GUMBO_CFLAGS= SYS_JBIG2DEC_CFLAGS=
            SYS_LIBJPEG_CFLAGS= SYS_ZLIB_CFLAGS=
        WORKING_DIRECTORY "${source}"
        LOGNAME "build-${TARGET_TRIPLET}-${config}")
    file(INSTALL "${source}/build/${config}/libmupdf.a"
                 "${source}/build/${config}/libmupdf-third.a"
        DESTINATION "${CURRENT_PACKAGES_DIR}/${libdir}")
endforeach()
file(INSTALL "${source}/include/mupdf" DESTINATION "${CURRENT_PACKAGES_DIR}/include")
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/libmupdf-config.cmake" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")

file(GLOB patterns "${source}/resources/hyphen/license/*.info")
vcpkg_install_copyright(FILE_LIST
    "${source}/COPYING" "${source}/thirdparty/lcms2/LICENSE"
    "${source}/source/fitz/bidi-imp.h" "${source}/source/fitz/crypt-aes.c"
    "${source}/source/fitz/crypt-arc4.c" "${source}/source/fitz/crypt-md5.c"
    "${source}/source/fitz/crypt-sha2.c" "${source}/include/mupdf/ucdn.h"
    "${source}/resources/fonts/urw/OFL.txt" "${source}/resources/fonts/noto/COPYING"
    "${source}/resources/fonts/han/LICENSE.txt" "${source}/resources/fonts/droid/NOTICE"
    "${source}/resources/fonts/sil/OFL.txt" "${source}/resources/hyphen/README" ${patterns})
