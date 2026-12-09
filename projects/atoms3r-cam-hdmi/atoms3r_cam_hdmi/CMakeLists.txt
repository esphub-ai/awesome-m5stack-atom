idf_component_register(
    SRCS
        "cam_hdmi.cpp"
        "hdmi_pipeline.c"
    INCLUDE_DIRS "."
    REQUIRES
        eh_agent
        esp_timer
        driver
        m5stack__m5gfx
        espressif__esp32-camera
)
