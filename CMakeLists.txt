cmake_minimum_required(VERSION 3.16)
project(GraphicSpot VERSION 0.3.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_compile_options(-Wall -Wextra -Werror)

# ============================================================================
# GraphicSpot Library: Strictly 3 Pure, Zero-Dependency Freestanding Modules
# ============================================================================

# 1. Core ABI: logical coords, 8 opcodes + canonical iterator, encoder, scene, tee
add_library(gsp_core STATIC
    src/core/gsp_ir.c
    src/core/gsp_enc.c
    src/core/gsp_scene.c
)
target_include_directories(gsp_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# 2. Standardized Serializable Wire ABI (TX & RX cleanly decoupled)
add_library(gsp_crc16 STATIC src/wire/gsp_crc16.c)
target_link_libraries(gsp_crc16 PUBLIC gsp_core)

add_library(gsp_wire_tx STATIC src/wire/gsp_wire_tx.c)
target_link_libraries(gsp_wire_tx PUBLIC gsp_core gsp_crc16)

add_library(gsp_wire_rx STATIC src/wire/gsp_wire_rx.c)
target_link_libraries(gsp_wire_rx PUBLIC gsp_core gsp_crc16)

# 3. Reference CPU Software Rasterizer (Golden Reference + GPU-less MCU fallback)
add_library(gsp_sw STATIC
    src/sw/gsp_sw_rast.c
    src/sw/gsp_font_ref.c
)
target_link_libraries(gsp_sw PUBLIC gsp_core)

# ============================================================================
# Unit Tests (Zero External Dependencies)
# ============================================================================
enable_testing()
add_executable(test_gsp tests/test_gsp.c)
target_link_libraries(test_gsp PRIVATE gsp_sw gsp_wire_tx gsp_wire_rx gsp_core)
add_test(NAME gsp_core_suite COMMAND test_gsp)

# ============================================================================
# External Consumer Examples (Platform adapters live strictly in examples/)
# ============================================================================
add_library(fpv_hud_app STATIC examples/fpv_hud/fpv_hud_app.c)
target_link_libraries(fpv_hud_app PUBLIC gsp_core)

# Minimal TX-only sender: links ONLY gsp_core + gsp_wire_tx (0 rasterizer, 0 fonts, 0 GUI!)
add_executable(demo_udp_tx examples/fpv_hud/demo_udp_tx.c)
target_link_libraries(demo_udp_tx PRIVATE fpv_hud_app gsp_wire_tx)

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(CAIRO QUIET cairo)
    pkg_check_modules(LIBPNG QUIET libpng)
    pkg_check_modules(X11 QUIET x11)

    if(LIBPNG_FOUND)
        set(MULTI_SRCS
            examples/fpv_hud/demo_multi_target.c
            examples/adapters/sink_y6uv44a2.c
        )
        if(CAIRO_FOUND)
            list(APPEND MULTI_SRCS examples/adapters/drv_cairo.c)
        endif()
        add_executable(demo_multi_target ${MULTI_SRCS})
        target_link_libraries(demo_multi_target PRIVATE
            fpv_hud_app gsp_sw gsp_wire_tx gsp_wire_rx ${LIBPNG_LIBRARIES} m)
        target_include_directories(demo_multi_target PRIVATE ${LIBPNG_INCLUDE_DIRS})
        if(CAIRO_FOUND)
            target_compile_definitions(demo_multi_target PRIVATE GSP_HAS_CAIRO=1)
            target_link_libraries(demo_multi_target PRIVATE ${CAIRO_LIBRARIES})
            target_include_directories(demo_multi_target PRIVATE ${CAIRO_INCLUDE_DIRS})
        endif()
    endif()

    if(CAIRO_FOUND)
        add_executable(demo_udp_viewer
            examples/fpv_hud/demo_udp_viewer.c
            examples/adapters/drv_cairo.c
        )
        target_link_libraries(demo_udp_viewer PRIVATE gsp_wire_rx gsp_core ${CAIRO_LIBRARIES} m)
        target_include_directories(demo_udp_viewer PRIVATE ${CAIRO_INCLUDE_DIRS})
        if(X11_FOUND)
            target_compile_definitions(demo_udp_viewer PRIVATE GSP_HAS_X11=1)
            target_link_libraries(demo_udp_viewer PRIVATE ${X11_LIBRARIES})
            target_include_directories(demo_udp_viewer PRIVATE ${X11_INCLUDE_DIRS})
        endif()
    endif()
endif()
