cmake_minimum_required(VERSION 3.16)
project(GraphicSpot VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_compile_options(-Wall -Wextra -Werror)

# ----------------------------------------------------------------------------
# Core library: pure freestanding C99/C11, zero external dependencies
# ----------------------------------------------------------------------------
add_library(gsp STATIC
    src/gsp_crc16.c
    src/gsp_enc.c
    src/gsp_wm.c
    src/gsp_font.c
    src/gsp_sw_raster.c
    src/targets/gsp_target_y6uv44a2.c
    src/gsp_remote_tx.c
    src/gsp_remote_rx.c
)
target_include_directories(gsp PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# ----------------------------------------------------------------------------
# Optional host backends (Cairo HiDPI vector renderer, X11 live window, libpng)
# ----------------------------------------------------------------------------
find_package(PkgConfig QUIET)
set(GSP_HAS_CAIRO FALSE)
set(GSP_HAS_PNG   FALSE)
set(GSP_HAS_X11   FALSE)

if(PkgConfig_FOUND)
    pkg_check_modules(CAIRO QUIET cairo)
    pkg_check_modules(LIBPNG QUIET libpng)
    pkg_check_modules(X11 QUIET x11)
    if(CAIRO_FOUND)
        set(GSP_HAS_CAIRO TRUE)
        add_library(gsp_cairo STATIC src/backends/gsp_cairo.c)
        target_link_libraries(gsp_cairo PUBLIC gsp ${CAIRO_LIBRARIES} m)
        target_include_directories(gsp_cairo PUBLIC ${CAIRO_INCLUDE_DIRS})
    endif()
    if(LIBPNG_FOUND)
        set(GSP_HAS_PNG TRUE)
    endif()
    if(X11_FOUND)
        set(GSP_HAS_X11 TRUE)
    endif()
endif()

# ----------------------------------------------------------------------------
# Unit tests (zero external deps)
# ----------------------------------------------------------------------------
enable_testing()
add_executable(test_gsp tests/test_gsp.c)
target_link_libraries(test_gsp PRIVATE gsp)
add_test(NAME gsp_core COMMAND test_gsp)

# ----------------------------------------------------------------------------
# Examples: Zero-byte-change FPV HUD across local targets & Remote GPU
# ----------------------------------------------------------------------------
add_library(fpv_hud_app STATIC examples/fpv_hud/fpv_hud_app.c)
target_link_libraries(fpv_hud_app PUBLIC gsp)

# Embedded-style UDP TX (zero GUI / PNG / Cairo deps!)
add_executable(demo_udp_tx examples/fpv_hud/demo_udp_tx.c)
target_link_libraries(demo_udp_tx PRIVATE fpv_hud_app gsp)

if(GSP_HAS_PNG)
    add_executable(demo_multi_target examples/fpv_hud/demo_multi_target.c)
    target_link_libraries(demo_multi_target PRIVATE fpv_hud_app gsp ${LIBPNG_LIBRARIES} m)
    target_include_directories(demo_multi_target PRIVATE ${LIBPNG_INCLUDE_DIRS})
    if(GSP_HAS_CAIRO)
        target_compile_definitions(demo_multi_target PRIVATE GSP_HAS_CAIRO=1)
        target_link_libraries(demo_multi_target PRIVATE gsp_cairo)
    endif()
endif()

if(GSP_HAS_CAIRO)
    add_executable(demo_udp_viewer examples/fpv_hud/demo_udp_viewer.c)
    target_link_libraries(demo_udp_viewer PRIVATE gsp_cairo gsp m)
    if(GSP_HAS_X11)
        target_compile_definitions(demo_udp_viewer PRIVATE GSP_HAS_X11=1)
        target_link_libraries(demo_udp_viewer PRIVATE ${X11_LIBRARIES})
        target_include_directories(demo_udp_viewer PRIVATE ${X11_INCLUDE_DIRS})
    endif()
endif()
