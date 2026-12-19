cmake_minimum_required(VERSION 3.16)
project(veebhaos VERSION 2.0.0 LANGUAGES C)

# Strict C11 Standard
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(BOARD "simulator" CACHE STRING "Target board (simulator, jio_f320b, obtel_b10)")

# Developer & Debugging Flags
option(ENABLE_ASAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

add_compile_options(-Wall -Wextra -pedantic -g)

if(BOARD STREQUAL "simulator")
    add_definitions(-DCONFIG_BOARD_SIMULATOR=1)
    set(VEEBHA_BOARD_SOURCES
        boards/simulator/board_info.c
        boards/simulator/sim_ui_main.c
    )
elseif(BOARD STREQUAL "jio_f320b")
    add_definitions(-DCONFIG_BOARD_JIO_F320B=1 -DCONFIG_KERNEL_LINUX=1)
    set(VEEBHA_BOARD_SOURCES
        boards/jio_f320b/board_info.c
        boards/jio_f320b/jio_evdev.c
        boards/jio_f320b/jio_main.c
    )
elseif(BOARD STREQUAL "obtel_b10")
    add_definitions(-DCONFIG_BOARD_OBTEL_B10=1)
endif()

if(ENABLE_ASAN)
    message(STATUS "Sanitizers enabled (-fsanitize=address,undefined)")
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

# Locate SDL2 Dependency (Simulator)
if(BOARD STREQUAL "simulator")
    find_package(SDL2 QUIET)
    if(NOT SDL2_FOUND)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(SDL2 REQUIRED sdl2)
    endif()
endif()

# VeebhaOS v2.0 Native Direct-Framebuffer UI Engine (Zero LVGL, Strict Zero-FPU)
set(VEEBHA_V2_SOURCES
    ${VEEBHA_BOARD_SOURCES}
    sdk/ui/src/veebha_ui.c
    sdk/ui/src/veebha_gfx.c
    sdk/ui/src/veebha_font_montserrat.c
    sdk/ui/src/veebha_font_deva.c
    sdk/ui/src/veebha_deva_demo.c
    sdk/ui/src/veebha_icons.c
    sdk/ui/src/veebha_emu_rot.c
    sdk/ui/src/veebha_widgets.c
    sdk/ui/src/veebha_textedit.c
    sdk/ui/src/veebha_panel.c
    sdk/ui/src/veebha_notif.c
    sdk/ui/src/veebha_phone.c
    sdk/ui/src/veebha_home.c
    sdk/ui/src/veebha_db.c
    sdk/ui/src/veebha_app_messages.c
    sdk/ui/src/veebha_app_contacts.c
    sdk/ui/src/veebha_app_tools.c
    sdk/ui/src/veebha_app_timer.c
    sdk/ui/src/veebha_app_sysinfo.c
    sdk/ui/src/veebha_app_music.c
    sdk/ui/src/veebha_app_files.c
    sdk/ui/src/veebha_app_games.c
    sdk/ui/src/veebha_app_chip8.c
    sdk/ui/src/veebha_app_gb.c
    sdk/ui/src/veebha_app_nes_ui.c
    sdk/ui/src/veebha_app_notes.c
    sdk/ui/src/veebha_app_alarm.c
    sdk/ui/src/veebha_app_recorder.c
    sdk/ui/src/veebha_app_camera.c
    sdk/ui/src/veebha_app_radio.c
    sdk/ui/src/veebha_app_snake.c
    sdk/ui/src/veebha_app_usb.c
    sdk/ui/src/veebha_app_monitor.c
    sdk/ui/src/veebha_app_mgr.c
    sdk/ui/src/veebha_app_j2me.c
    sdk/ui/src/veebha_j2me_stubs.c
    sdk/ui/src/veebha_app_img.c
    sdk/ui/src/veebha_app_reader.c
    third_party/tjpgdec/tjpgd.c
    third_party/stb/stbi_jpg.c
    sdk/ui/src/veebha_shell.c
    sdk/ui/src/veebha_shell_fs.c
    sdk/ui/src/veebha_shell_hw.c
)

# Main executable target: veebha_os / veebha_ui_sim
add_executable(veebha_os ${VEEBHA_V2_SOURCES})

target_include_directories(veebha_os PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/boards
    ${CMAKE_CURRENT_SOURCE_DIR}/sdk/include
    ${CMAKE_CURRENT_SOURCE_DIR}/sdk/ui/include
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/tjpgdec
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb
)

if(BOARD STREQUAL "simulator")
    if(TARGET SDL2::SDL2)
        target_link_libraries(veebha_os PRIVATE SDL2::SDL2)
    elseif(TARGET SDL2::SDL2-static)
        target_link_libraries(veebha_os PRIVATE SDL2::SDL2-static)
    elseif(SDL2_LIBRARIES)
        target_link_libraries(veebha_os PRIVATE ${SDL2_LIBRARIES})
        target_include_directories(veebha_os PRIVATE ${SDL2_INCLUDE_DIRS})
    else()
        target_link_libraries(veebha_os PRIVATE SDL2)
    endif()

    add_custom_target(veebha_ui_sim ALL
        COMMAND ${CMAKE_COMMAND} -E create_symlink $<TARGET_FILE_NAME:veebha_os> ${CMAKE_CURRENT_BINARY_DIR}/veebha_ui_sim
        DEPENDS veebha_os
    )
endif()

target_link_libraries(veebha_os PRIVATE m pthread)
