# Build upstream XasWorks/esp-libopus from immutable tarball.
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    include(FetchContent)
    FetchContent_Declare(esp_libopus_src
        URL https://codeload.github.com/XasWorks/esp-libopus/tar.gz/260b16cc540285e84220c709de1bb2796ea7ec41
        URL_HASH SHA256=d54c0b0eab0530ced668ed3be046ad65317fd08e499cf2f262f61722779ac2ee)
    FetchContent_GetProperties(esp_libopus_src)
    if(NOT esp_libopus_src_POPULATED)
        FetchContent_Populate(esp_libopus_src)
    endif()

    set(opus_dir "${esp_libopus_src_SOURCE_DIR}")
    include("${opus_dir}/celt_sources.mk")
    include("${opus_dir}/opus_sources.mk")
    include("${opus_dir}/silk_sources.mk")

    set(opus_srcs "")
    foreach(rel ${CELT_SOURCES} ${OPUS_SOURCES} ${SILK_SOURCES} ${SILK_SOURCES_FIXED})
        list(APPEND opus_srcs "${opus_dir}/${rel}")
    endforeach()
    set(opus_includes "${opus_dir}/include")
    set(opus_priv_includes
        "${opus_dir}/celt"
        "${opus_dir}/silk"
        "${opus_dir}/silk/fixed"
        "${opus_dir}/src"
    )
endif()

idf_component_register(
    SRCS ${opus_srcs}
    INCLUDE_DIRS ${opus_includes}
    PRIV_INCLUDE_DIRS ${opus_priv_includes}
)

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    target_compile_options(${COMPONENT_LIB} PRIVATE
        -DHAVE_ALLOCA_H -DHAVE_LRINT -DHAVE_LRINTF -DFIXED_POINT -DDISABLE_FLOAT_API
        -DHAVE_MEMORY_H -DUSE_ALLOCA -DOPUS_BUILD -O2
        -Wno-error=maybe-uninitialized
        -Wno-error=stringop-overread)
endif()
