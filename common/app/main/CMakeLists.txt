if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
    set(mqtt_component espressif__mqtt)
else()
    set(mqtt_component mqtt)
endif()
idf_component_register(SRC_DIRS "${EH_PROJECT_DIR}"
    INCLUDE_DIRS "${EH_PROJECT_DIR}"
    PRIV_REQUIRES nvs_flash esp_driver_gpio
    REQUIRES eh_agent driver esp_eth esp_netif esp_lcd spi_flash esp_timer esp_hw_support ${mqtt_component})

if(DEFINED EH_BOOT_KEY)
    target_sources(${COMPONENT_LIB} PRIVATE "boot_key.c")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BOOT_KEY_GPIO=${EH_BOOT_KEY})
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=app_main")
endif()
