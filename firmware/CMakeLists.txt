cmake_minimum_required(VERSION 3.22)
set(IDF_TARGET esp32p4)
if(NOT DEFINED ENV{ESP_IDF_VERSION}) # without it, the Wi-Fi settings vanish and the build goes on
    message(FATAL_ERROR "Build with tools\\idf.ps1")
endif()

if(NOT EXISTS "${CMAKE_SOURCE_DIR}/main/update_key.der")
    message(FATAL_ERROR "First make your own key for updates: python tools/make_update.py key")
endif()

# ESP-IDF asks git for its own version, and git then creates a lock file in that folder. Nothing here changes ESP-IDF,
# so it does not get to see git. The bootloader is a build of its own (see below).
set(CMAKE_DISABLE_FIND_PACKAGE_Git ON)

# This project's own version, such as 2026-12-28.1530-7b11be9: when the last commit was made, in UTC, and which one it is. The
# panel takes only an update that is newer (update.c). A new commit changes logs/HEAD, and then this is read again.
execute_process(COMMAND "${CMAKE_COMMAND}" -E env TZ=UTC0 git -C "${CMAKE_SOURCE_DIR}" log -1 --date=format-local:%Y-%m-%d.%H%M --format=%cd
    OUTPUT_VARIABLE time OUTPUT_STRIP_TRAILING_WHITESPACE)
execute_process(COMMAND git -C "${CMAKE_SOURCE_DIR}" describe --always --dirty --exclude=*
    OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE)
set(PROJECT_VER "${time}-${commit}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/../.git/logs/HEAD")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(EXTRA_CMAKE_ARGS "-DCMAKE_DISABLE_FIND_PACKAGE_Git=ON" APPEND)
project(tokentanks)

# The Wi-Fi driver takes the memory for its packets from the PSRAM. Its own files stay as they are
idf_component_get_property(hosted espressif__esp_hosted COMPONENT_LIB)
target_compile_options(${hosted} PRIVATE "SHELL:-include \"${CMAKE_SOURCE_DIR}/main/packet_memory.h\"")
idf_component_get_property(ssh david-cermak__libssh COMPONENT_LIB)
target_compile_options(${ssh} PRIVATE "SHELL:-include \"${CMAKE_SOURCE_DIR}/main/ssh_memory.h\"")

# Nothing here may ever write permanent bits into the chip: neither by a setting nor by linked code.
include(permanent_bits.cmake)
idf_build_get_property(settings SDKCONFIG)
stop_on_permanent_bits("${settings}")
foreach(program tokentanks bootloader/bootloader)
    get_filename_component(name ${program} NAME)
    add_custom_target(check_${name} ALL
        COMMAND ${CMAKE_COMMAND} "-DNM=${CMAKE_NM}" "-DELF=${CMAKE_BINARY_DIR}/${program}.elf"
                -P "${CMAKE_SOURCE_DIR}/permanent_bits_elf.cmake" VERBATIM)
    add_dependencies(flash check_${name})
endforeach()
add_dependencies(check_tokentanks tokentanks.elf)
add_dependencies(check_bootloader bootloader)
add_dependencies(app-flash check_tokentanks)
add_dependencies(bootloader-flash check_bootloader)
