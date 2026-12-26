cmake_minimum_required(VERSION 3.7)
project(Filters)

include(filters.cmake)

add_definitions(-fpic)

SET(ECAD_SRC
        ${CMAKE_CURRENT_SOURCE_DIR}/dec_ecad.c
        ${CMAKE_CURRENT_SOURCE_DIR}/ecad.c
        ${CMAKE_CURRENT_SOURCE_DIR}/ecad_raster.c
        ${CMAKE_CURRENT_SOURCE_DIR}/ecad_layout.c
        ${CMAKE_CURRENT_SOURCE_DIR}/ecad_gds.c
        ${CMAKE_CURRENT_SOURCE_DIR}/ecad_oasis.c
        ${CMAKE_CURRENT_SOURCE_DIR}/ecad_gerber.c
)

# No third-party archive: zlib (emscripten's port) inflates the .gz files and the
# blocks of OASIS.
SET(ECAD_LIBS)

SET(ECAD_INC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

add_filter(ecad
        "${ECAD_SRC}"
        "${ECAD_LIBS}"
        []
        ""
        "${ECAD_INC}"
        "-s USE_ZLIB=1 -lz"
        "1")
