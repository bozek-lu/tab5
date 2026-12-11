idf_component_register(
    SRCS "main.c" "wifi.c" "homepi.c" "fonts.c" "ui_home.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_netif esp_event esp_http_client nvs_flash json
    EMBED_FILES "fonts/Montserrat-Medium.ttf" "fonts/DejaVuSans.ttf")
