idf_component_register(
    SRCS "main.c" "wifi.c" "homepi.c" "fonts.c" "ui.c" "remote.c" "orient.c" "sdcard.c" "battery.c" "jpegenc.c" "camera.c" "creds.c" "events.c" "power.c" "talk.c" "piano.c" "practice.c" "song.c" "tutor.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_netif esp_event esp_http_client esp_http_server esp_app_format app_update
             esp_timer nvs_flash json mbedtls fatfs esp_driver_jpeg esp_driver_ppa esp_https_ota mbedtls esp_driver_i2c esp_pm esp_codec_dev usb usb_midi_host
    EMBED_FILES "fonts/Montserrat-Medium.ttf" "fonts/DejaVuSans.ttf"
    EMBED_TXTFILES "web/index.html")

# Wi-Fi credentials from the git-ignored secrets.h. A compile flag (not __has_include) so ccache
# notices; after creating secrets.h for the first time run `idf.py reconfigure` once.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/secrets.h")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TAB5_HAVE_SECRETS=1)
endif()
