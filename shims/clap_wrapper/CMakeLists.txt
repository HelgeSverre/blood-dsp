cmake_minimum_required(VERSION 3.21)
cmake_policy(SET CMP0091 NEW)

set(CMAKE_OSX_DEPLOYMENT_TARGET "14.4" CACHE STRING "Minimum macOS version")

project(blood-dsp-gain-wrappers
    VERSION 0.1.0
    LANGUAGES C CXX
)

if (APPLE)
    enable_language(OBJC)
    enable_language(OBJCXX)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CLAP_WRAPPER_CXX_STANDARD 17 CACHE STRING "" FORCE)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

get_filename_component(BLOOD_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

set(CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES OFF CACHE BOOL "" FORCE)
set(CLAP_WRAPPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CLAP_SDK_ROOT "${BLOOD_REPO_ROOT}/shims/vendor/clap" CACHE PATH "" FORCE)
set(VST3_SDK_ROOT "${BLOOD_REPO_ROOT}/build/deps/vst3sdk" CACHE PATH "" FORCE)
set(AUDIOUNIT_SDK_ROOT "${BLOOD_REPO_ROOT}/build/deps/AudioUnitSDK" CACHE PATH "" FORCE)
set(BLOOD_GAIN_CORE_LIB "${BLOOD_REPO_ROOT}/build/m0/libgain_core.a" CACHE FILEPATH "Static Blood DSP core archive")
set(BLOOD_OUTPUT_DIR "${BLOOD_REPO_ROOT}/output" CACHE PATH "Staged plugin bundle output directory")
set(BLOOD_RT_PREFIX "bloodgain" CACHE STRING "Blood runtime symbol prefix")

if (NOT EXISTS "${BLOOD_GAIN_CORE_LIB}")
    message(FATAL_ERROR "Missing ${BLOOD_GAIN_CORE_LIB}. Build Blood core first (just build-m0).")
endif()

# Provide header-only `clap` target directly from vendored CLAP 1.2.11 headers
add_library(clap INTERFACE)
target_include_directories(clap INTERFACE "${BLOOD_REPO_ROOT}/shims/vendor/clap/include")

add_subdirectory("${BLOOD_REPO_ROOT}/build/deps/clap-wrapper" "${CMAKE_BINARY_DIR}/clap-wrapper" EXCLUDE_FROM_ALL)

# Static CLAP implementation library wrapping Blood core (`BLOOD_CLAP_NO_EXPORT_ENTRY` defers
# `clap_entry` export to `gain_clap_entry.cpp` so clap-wrapper can statically link it into VST3/AUv2)
add_library(blood_gain_clap_impl STATIC
    "${BLOOD_REPO_ROOT}/shims/clap_entry/clap_entry_shim.c"
)
target_compile_definitions(blood_gain_clap_impl PRIVATE
    BLOOD_RT_PREFIX=${BLOOD_RT_PREFIX}
    BLOOD_CLAP_NO_EXPORT_ENTRY=1
)
target_include_directories(blood_gain_clap_impl PUBLIC
    "${BLOOD_REPO_ROOT}/shims/include"
    "${BLOOD_REPO_ROOT}/shims/clap_entry"
)
target_link_libraries(blood_gain_clap_impl PUBLIC
    clap
    "${BLOOD_GAIN_CORE_LIB}"
)
if (APPLE)
    target_link_libraries(blood_gain_clap_impl PUBLIC pthread m)
endif()

make_clapfirst_plugins(
    TARGET_NAME blood_gain
    IMPL_TARGET blood_gain_clap_impl
    OUTPUT_NAME "Gain"
    ENTRY_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/gain_clap_entry.cpp"
    BUNDLE_IDENTIFIER "com.helgesverre.blood-dsp.gain"
    BUNDLE_VERSION "${PROJECT_VERSION}"
    COPY_AFTER_BUILD FALSE
    PLUGIN_FORMATS CLAP VST3 AUV2
    ASSET_OUTPUT_DIRECTORY "${BLOOD_OUTPUT_DIR}"
)

# Enforce strict plugin symbol hygiene so multiple Blood DSP plugins never collide in a DAW host
# (Note: clap-wrapper locates its embedded entry via CFBundleGetDataPointerForName("clap_entry"))
if (APPLE)
    target_link_options(blood_gain_clap PRIVATE "-Wl,-exported_symbol,_clap_entry")
    target_link_options(blood_gain_vst3 PRIVATE
        "-Wl,-exported_symbol,_GetPluginFactory"
        "-Wl,-exported_symbol,_bundleEntry"
        "-Wl,-exported_symbol,_bundleExit"
        "-Wl,-exported_symbol,_clap_entry"
    )
    target_link_options(blood_gain_auv2 PRIVATE
        "-Wl,-exported_symbol,_wrapAsAUV2_inst0Factory"
        "-Wl,-exported_symbol,_clap_entry"
    )
endif()
