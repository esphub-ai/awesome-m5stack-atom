# Build upstream ciniml/libpeer from immutable tarball.
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    include(FetchContent)
    FetchContent_Declare(libpeer_src
        URL https://codeload.github.com/ciniml/libpeer/tar.gz/d7d480cb64ff3f89cf9ba168112ca9d4c5b5b3ce
        URL_HASH SHA256=2fa771289c85e5a7d9a7494fb3ac9bc1365a33d511a57b4484702c9ddaffe705)
    FetchContent_GetProperties(libpeer_src)
    if(NOT libpeer_src_POPULATED)
        FetchContent_Populate(libpeer_src)
    endif()

    set(peer_src_dir "${libpeer_src_SOURCE_DIR}/src")
    configure_file("${CMAKE_CURRENT_LIST_DIR}/config.h" "${peer_src_dir}/config.h" COPYONLY)

    set(peer_pub_inc "${CMAKE_CURRENT_BINARY_DIR}/peer_include")
    file(MAKE_DIRECTORY "${peer_pub_inc}")
    foreach(hdr peer.h peer_connection.h peer_signaling.h)
        configure_file("${peer_src_dir}/${hdr}" "${peer_pub_inc}/${hdr}" COPYONLY)
    endforeach()

    file(GLOB peer_srcs "${peer_src_dir}/*.c")
endif()

idf_component_register(
    SRCS ${peer_srcs}
    INCLUDE_DIRS ${peer_pub_inc}
    PRIV_INCLUDE_DIRS ${peer_src_dir}
    REQUIRES mbedtls srtp json esp_netif
)

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE
        ESP32
        CONFIG_USE_LWIP=1
        __BYTE_ORDER=__LITTLE_ENDIAN
        HTTP_DO_NOT_USE_CUSTOM_CONFIG
        MQTT_DO_NOT_USE_CUSTOM_CONFIG
        CONFIG_USE_USRSCTP=0
        DISABLE_PEER_SIGNALING=0)
    target_compile_options(${COMPONENT_LIB} PRIVATE
        -Wno-error=restrict
        -Wno-error=stringop-truncation)
endif()
