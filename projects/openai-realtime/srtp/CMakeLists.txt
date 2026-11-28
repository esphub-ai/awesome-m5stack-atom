# Build upstream sepfy/esp_ports + sepfy/libsrtp from immutable tarballs.
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    include(FetchContent)
    FetchContent_Declare(srtp_port_src
        URL https://codeload.github.com/sepfy/esp_ports/tar.gz/f39a4a2c70a4b7d09f9f852a58b5ea39b9c1182c
        URL_HASH SHA256=f626cfeff612058eb027027c03e74fd643c074e1a7839c31b684f52ed5b4aee6)
    FetchContent_GetProperties(srtp_port_src)
    if(NOT srtp_port_src_POPULATED)
        FetchContent_Populate(srtp_port_src)
    endif()

    FetchContent_Declare(libsrtp_src
        URL https://codeload.github.com/sepfy/libsrtp/tar.gz/305fe7e72f646f8af71f39af7477fbaa0fc00102
        URL_HASH SHA256=ac38efccc283022e9d470834ff7b38b5864301dcde97a2fb33cfbe907dbf25c6)
    FetchContent_GetProperties(libsrtp_src)
    if(NOT libsrtp_src_POPULATED)
        FetchContent_Populate(libsrtp_src)
    endif()

    set(s "${libsrtp_src_SOURCE_DIR}")
    set(srtp_srcs
        "${s}/srtp/ekt.c"
        "${s}/srtp/srtp.c"
        "${s}/crypto/cipher/cipher.c"
        "${s}/crypto/cipher/null_cipher.c"
        "${s}/crypto/cipher/aes.c"
        "${s}/crypto/cipher/aes_icm.c"
        "${s}/crypto/hash/auth.c"
        "${s}/crypto/hash/null_auth.c"
        "${s}/crypto/hash/hmac.c"
        "${s}/crypto/hash/sha1.c"
        "${s}/crypto/kernel/alloc.c"
        "${s}/crypto/kernel/crypto_kernel.c"
        "${s}/crypto/kernel/err.c"
        "${s}/crypto/kernel/key.c"
        "${s}/crypto/math/datatypes.c"
        "${s}/crypto/math/stat.c"
        "${s}/crypto/replay/rdb.c"
        "${s}/crypto/replay/rdbx.c"
        "${s}/crypto/replay/ut_sim.c"
    )
    set(srtp_includes
        "${srtp_port_src_SOURCE_DIR}/esp-port"
        "${s}/include"
        "${s}/crypto/include"
    )
endif()

idf_component_register(
    SRCS ${srtp_srcs}
    INCLUDE_DIRS ${srtp_includes}
)

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    target_compile_definitions(${COMPONENT_LIB} PUBLIC HAVE_CONFIG_H)
    target_compile_options(${COMPONENT_LIB} PRIVATE
        -Wno-error=incompatible-pointer-types
        -Wno-maybe-uninitialized)
endif()
