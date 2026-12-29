set(font "${CMAKE_CURRENT_LIST_DIR}/../font/matrix16.bin")
file(SHA256 "${font}" font_sha)
if(NOT font_sha STREQUAL "286f12d1bb247bbd044771a9ea1234ec0f3a26ebc267d4b8c869edc4a8c006aa")
    message(FATAL_ERROR "Unexpected D1 Matrix 19 font. Verify font source and license.")
endif()
file(SIZE "${CMAKE_CURRENT_LIST_DIR}/web/index.html" web_size)
if(web_size GREATER 40960)
    message(FATAL_ERROR "AP page exceeds 40 KiB")
endif()
idf_component_register(
    SRCS "d1_pad.c" "d1_stadia.c" "d1_snake.c" "d1_game.c" "d1_ball.c" "d1_race.c" "main.c" "d1_console.c" "d1_display.c" "d1_power.c" "d1_scan.c" "d1_render.c" "d1_pattern.c"
        "d1_setup.c" "d1_store.c" "d1_web.c" "d1_policy.c" "d1_network.c" "d1_cloud.c" "d1_mailbox.c" "d1_mailbox_http.c" "d1_selftest.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES bt esp_driver_gpio esp_driver_spi esp_driver_gptimer esp_driver_i2c
        esp_driver_usb_serial_jtag esp_timer freertos esp_rom soc esp_common esp_system
        esp_psram app_update esp_partition nvs_flash espcoredump esp_app_format esp_stdio
        vfs heap log esp_wifi esp_netif esp_event esp_hw_support esp-tls mbedtls lwip
        esp_http_client esp_http_server esp_security esp_bootloader_format bootloader_support
    EMBED_FILES "${font}" "web/index.html" "web/setup.html")
target_compile_options(${COMPONENT_LIB} PRIVATE -Werror -Wformat=2)
