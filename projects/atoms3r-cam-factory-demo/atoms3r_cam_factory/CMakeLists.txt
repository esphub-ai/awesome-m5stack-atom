if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    include(FetchContent)
    FetchContent_Declare(atoms3r_cam_upstream
        URL https://codeload.github.com/m5stack/AtomS3R-CAM-UserDemo/tar.gz/be215f1d8458dec0a4ee9bb210104c8fdd8c8dc5
        URL_HASH SHA256=3978d02a924d4f96a89bcbdb429feb3c0396bbe5fdd047e784ab0dd952221580
        PATCH_COMMAND git apply --no-index --whitespace=nowarn "${CMAKE_CURRENT_LIST_DIR}/esphub.patch")
    FetchContent_Declare(mooncake
        URL https://codeload.github.com/Forairaaaaa/mooncake/tar.gz/52ce99196438ba03706cbb6aca33049520ccba3e
        URL_HASH SHA256=3e181e08547ce209ff6778b99c3256af0e12d8077aec8878eac65ed47af8dc26)

    foreach(dep atoms3r_cam_upstream mooncake)
        FetchContent_GetProperties(${dep})
        if(NOT ${dep}_POPULATED)
            FetchContent_Populate(${dep})
        endif()
    endforeach()

    set(demo "${atoms3r_cam_upstream_SOURCE_DIR}/main")
    file(GLOB_RECURSE sources
        "${demo}/*.c" "${demo}/*.cpp"
        "${mooncake_SOURCE_DIR}/src/*.c" "${mooncake_SOURCE_DIR}/src/*.cpp")
    set_source_files_properties("${demo}/usb_webcam_main.cpp"
        PROPERTIES COMPILE_DEFINITIONS "app_main=atoms3r_cam_factory_main")
    set(includes
        "${demo}"
        "${mooncake_SOURCE_DIR}/src"
        "${mooncake_SOURCE_DIR}/src/spdlog/include")
endif()

idf_component_register(
    SRCS ${sources}
    PRIV_INCLUDE_DIRS ${includes}
    PRIV_REQUIRES eh_agent espressif__arduino-esp32 esp32async__asynctcp
        esp32async__espasyncwebserver bblanchon__arduinojson espressif__esp32-camera
        espressif__usb_device_uvc espressif__tinyusb m5stack__m5unified m5stack__m5gfx
        driver esp_driver_gpio esp_driver_rmt esp_partition spi_flash
        esp_timer esp_wifi esp_netif esp_event nvs_flash)

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE
        CONFIG_CAMERA_XCLK_FREQ=20000000
        CONFIG_CAMERA_MODULE_M5STACK_ATOMS3R_CAM=1)
    target_compile_options(${COMPONENT_LIB} PRIVATE
        -Wno-error
        $<$<COMPILE_LANGUAGE:CXX>:-Wno-dangling-reference>)

    # Arduino WiFi.h exposes Wi-Fi and provisioning headers to its consumers.
    idf_component_get_property(arduino espressif__arduino-esp32 COMPONENT_LIB)
    target_link_libraries(${arduino} INTERFACE idf::esp_wifi idf::espressif__network_provisioning)

    # M5GFX 0.3.0 board detection includes esp_psram.h when PSRAM is enabled.
    idf_component_get_property(gfx m5stack__m5gfx COMPONENT_LIB)
    idf_component_get_property(psram esp_psram COMPONENT_LIB)
    target_link_libraries(${gfx} PRIVATE ${psram})

    # Register the upstream AssetPool.bin image for the custom assetpool data partition.
    set(asset_pool_src "${atoms3r_cam_upstream_SOURCE_DIR}/asset_pool_gen/output/AssetPool.bin")
    set(asset_pool_bin "${CMAKE_BINARY_DIR}/assetpool.bin")
    configure_file("${asset_pool_src}" "${asset_pool_bin}" COPYONLY)
    partition_table_get_partition_info(asset_pool_offset "--partition-name assetpool" "offset")
    esptool_py_flash_target_image(flash "assetpool" "${asset_pool_offset}" "${asset_pool_bin}")
endif()
