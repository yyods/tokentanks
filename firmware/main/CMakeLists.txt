file(GLOB fonts fonts/*.c)
set(sources accounts.c app_main.c chart.c detail_screen.c details.c diagnostics_screen.c display.c history.c home_screen.c light.c line.c link.c network.c night_screen.c page.c programs.c report.c rules.c server.c server_screen.c settings.c settings_screen.c status.c thai.c touch.c ui.c update.c wifi_screen.c ${fonts})
if(CONFIG_TOKENTANKS_DEBUG)
    list(APPEND sources debug_console.c)
endif()
idf_component_register(SRCS ${sources} INCLUDE_DIRS "."
    EMBED_FILES update_key.der
    LDFRAGMENTS linker.lf
    PRIV_REQUIRES app_update bootloader_support esp_app_format esp_driver_gptimer esp_driver_ledc esp_driver_uart esp_event esp_http_server esp_netif esp_partition esp_psram esp_timer esp_wifi espcoredump hal json lwip mbedtls mdns nvs_flash spi_flash)

# The settings page is packed. A browser unpacks it, and over a weak Wi-Fi it is there three times as fast
idf_build_get_property(python PYTHON)
set(page "${CMAKE_CURRENT_BINARY_DIR}/page.html.gz")
add_custom_command(OUTPUT "${page}" DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/page.html" VERBATIM
    COMMAND "${python}" -c "import gzip, sys; open(sys.argv[2], 'wb').write(gzip.compress(open(sys.argv[1], 'rb').read(), mtime=0))"
            "${CMAKE_CURRENT_SOURCE_DIR}/page.html" "${page}")
add_custom_target(packed_page DEPENDS "${page}")
target_add_binary_data(${COMPONENT_LIB} "${page}" BINARY DEPENDS packed_page)

# The board package's version, for the command "status". The manifest pins it exactly.
file(STRINGS idf_component.yml package REGEX "waveshare/esp32_p4_wifi6_touch_lcd_7b:")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" package "${package}")
target_compile_definitions(${COMPONENT_LIB} PRIVATE BOARD_PACKAGE_VERSION="${package}")
