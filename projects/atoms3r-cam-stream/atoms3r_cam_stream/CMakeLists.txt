idf_component_register(
    SRCS "cam_stream.c"
    INCLUDE_DIRS "."
    REQUIRES
        eh_agent
        esp_http_server
        esp_netif
        esp_wifi
        esp_timer
        esp_event
        driver
)
