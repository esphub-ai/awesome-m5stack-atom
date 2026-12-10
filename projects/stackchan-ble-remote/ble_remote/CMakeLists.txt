idf_component_register(
    SRCS
        "hw_joystick.cpp"
        "ble_central.cpp"
        "remote_app.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        eh_agent
        bt
        driver
        nvs_flash
        esp_timer
        esp_driver_gpio
        esp_driver_ledc
        m5stack__m5gfx
        espressif__led_strip
)
