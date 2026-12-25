idf_component_register(
    SRCS "main.c" "wifi.c" "homepi.c" "offline.c" "reminder.c" "face.c" "pandora.c" "fonts.c" "ui.c" "remote.c" "orient.c" "sdcard.c" "battery.c" "jpegenc.c" "camera.c" "creds.c" "events.c" "crash.c" "power.c" "talk.c" "piano.c" "practice.c" "song.c" "tutor.c" "stats.c" "lv_psram.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_netif esp_event esp_http_client esp_http_server esp_app_format app_update
             esp_timer nvs_flash json mbedtls fatfs esp_driver_jpeg esp_driver_ppa esp_https_ota mbedtls esp_driver_i2c esp_pm esp_codec_dev usb usb_midi_host esp_driver_tsens
    EMBED_FILES "fonts/Montserrat-Medium.ttf" "fonts/DejaVuSans.ttf" "fonts/IBMPlexMono-Regular.ttf"
    EMBED_TXTFILES "web/index.html")

# Wi-Fi credentials from the git-ignored secrets.h. A compile flag (not __has_include) so ccache
# notices; after creating secrets.h for the first time run `idf.py reconfigure` once.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/secrets.h")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TAB5_HAVE_SECRETS=1)
endif()

# Crash reports (crash.c): keep a copy of the panic handler's output, which it writes straight to the UART
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler" "-Wl,--wrap=uart_hal_write_txfifo")

# LVGL's allocations in PSRAM (lv_psram.c): its many small ones would otherwise fill internal RAM
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=lv_malloc_core" "-Wl,--wrap=lv_realloc_core"
                      "-Wl,--undefined=__wrap_lv_malloc_core" "-Wl,--undefined=__wrap_lv_realloc_core")
