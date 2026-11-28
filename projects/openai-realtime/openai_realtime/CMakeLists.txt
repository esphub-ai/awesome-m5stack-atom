# Build upstream ciniml/openai-realtime-embedded-sdk from immutable source.
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    include(FetchContent)
    FetchContent_Declare(openai_realtime_src
        URL https://codeload.github.com/ciniml/openai-realtime-embedded-sdk/tar.gz/1461a15048ee4e6ad135d39e44b8aa6fa3392f77
        URL_HASH SHA256=59f0266ad8dc5ce5f557fc85603ca0ee974151df8b2b6a6c812c942f81607c71
        PATCH_COMMAND git apply --no-index --whitespace=nowarn "${CMAKE_CURRENT_LIST_DIR}/esphub.patch")
    FetchContent_GetProperties(openai_realtime_src)
    if(NOT openai_realtime_src_POPULATED)
        FetchContent_Populate(openai_realtime_src)
    endif()

    set(oai_src "${openai_realtime_src_SOURCE_DIR}/src")
    set(oai_sources
        "${oai_src}/webrtc.cpp"
        "${oai_src}/main.cpp"
        "${oai_src}/http.cpp"
        "${oai_src}/bsp.cpp"
        "${oai_src}/wifi.cpp"
        "${oai_src}/media.cpp"
    )
    set(oai_embed "${oai_src}/index.html")
    set_source_files_properties("${oai_src}/main.cpp" PROPERTIES
        COMPILE_DEFINITIONS "app_main=openai_realtime_main")
endif()

idf_component_register(
    SRCS ${oai_sources}
    EMBED_FILES ${oai_embed}
    PRIV_INCLUDE_DIRS ${oai_src}
    PRIV_REQUIRES eh_agent driver esp_wifi esp_netif esp_event nvs_flash peer esp_psram
        esp-libopus esp_http_client esp_timer wifi_provisioning esp_http_server
        m5stack__m5unified
    WHOLE_ARCHIVE
)

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE
        OPENAI_REALTIMEAPI=\"https://api.openai.com/v1/realtime?model=gpt-4o-mini-realtime-preview-2024-12-17\")
    target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-missing-field-initializers)
endif()
