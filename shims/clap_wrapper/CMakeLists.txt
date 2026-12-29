cmake_minimum_required(VERSION 3.21)
cmake_policy(SET CMP0091 NEW)

set(CMAKE_OSX_DEPLOYMENT_TARGET "14.4" CACHE STRING "Minimum macOS version")

project(blood-dsp-wrappers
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
set(BLOOD_OUTPUT_DIR "${BLOOD_REPO_ROOT}/output" CACHE PATH "Staged plugin bundle output directory")

# Provide header-only `clap` target directly from vendored CLAP 1.2.11 headers
add_library(clap INTERFACE)
target_include_directories(clap INTERFACE "${BLOOD_REPO_ROOT}/shims/vendor/clap/include")

add_subdirectory("${BLOOD_REPO_ROOT}/build/deps/clap-wrapper" "${CMAKE_BINARY_DIR}/clap-wrapper" EXCLUDE_FROM_ALL)

function(blood_add_plugin TARGET_NAME OUTPUT_NAME BUNDLE_ID PROFILE_ID RT_PREFIX CORE_LIB PLUGIN_COUNT)
    if (NOT EXISTS "${CORE_LIB}")
        message(FATAL_ERROR "Missing ${CORE_LIB}. Build Blood core libraries first (just build-core).")
    endif()

    set(IMPL_TARGET "${TARGET_NAME}_clap_impl")
    add_library(${IMPL_TARGET} STATIC
        "${BLOOD_REPO_ROOT}/shims/clap_entry/clap_entry_shim.c"
    )
    target_compile_definitions(${IMPL_TARGET} PRIVATE
        BLOOD_PLUGIN_PROFILE=${PROFILE_ID}
        BLOOD_RT_PREFIX=${RT_PREFIX}
        BLOOD_CLAP_NO_EXPORT_ENTRY=1
    )
    target_include_directories(${IMPL_TARGET} PUBLIC
        "${BLOOD_REPO_ROOT}/shims/include"
        "${BLOOD_REPO_ROOT}/shims/clap_entry"
    )
    target_link_libraries(${IMPL_TARGET} PUBLIC
        clap
        "${CORE_LIB}"
    )
    if (APPLE)
        target_link_libraries(${IMPL_TARGET} PUBLIC pthread m)
    endif()

    make_clapfirst_plugins(
        TARGET_NAME ${TARGET_NAME}
        IMPL_TARGET ${IMPL_TARGET}
        OUTPUT_NAME "${OUTPUT_NAME}"
        ENTRY_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/gain_clap_entry.cpp"
        BUNDLE_IDENTIFIER "${BUNDLE_ID}"
        BUNDLE_VERSION "${PROJECT_VERSION}"
        COPY_AFTER_BUILD FALSE
        PLUGIN_FORMATS CLAP VST3 AUV2
        ASSET_OUTPUT_DIRECTORY "${BLOOD_OUTPUT_DIR}"
    )

    if (APPLE)
        target_link_options(${TARGET_NAME}_clap PRIVATE "-Wl,-exported_symbol,_clap_entry")
        target_link_options(${TARGET_NAME}_vst3 PRIVATE
            "-Wl,-exported_symbol,_GetPluginFactory"
            "-Wl,-exported_symbol,_bundleEntry"
            "-Wl,-exported_symbol,_bundleExit"
            "-Wl,-exported_symbol,_clap_entry"
        )
        set(AUV2_EXPORTS "-Wl,-exported_symbol,_clap_entry")
        math(EXPR LAST_IDX "${PLUGIN_COUNT} - 1")
        foreach(IDX RANGE 0 ${LAST_IDX})
            list(APPEND AUV2_EXPORTS "-Wl,-exported_symbol,_wrapAsAUV2_inst${IDX}Factory")
        endforeach()
        target_link_options(${TARGET_NAME}_auv2 PRIVATE ${AUV2_EXPORTS})
    endif()
endfunction()

blood_add_plugin(
    blood_gain "Gain" "com.helgesverre.blood-dsp.gain"
    1 "bloodgain" "${BLOOD_REPO_ROOT}/build/m0/libgain_core.a" 1
)
blood_add_plugin(
    blood_reverberb "Reverberb" "com.helgesverre.blood-dsp.reverberb"
    2 "bloodrvrb" "${BLOOD_REPO_ROOT}/build/m2/libreverberb_core.a" 1
)
blood_add_plugin(
    blood_threeohthree "ThreeOhThree" "com.helgesverre.blood-dsp.threeohthree"
    3 "blood303" "${BLOOD_REPO_ROOT}/build/m2/libthreeohthree_core.a" 1
)
blood_add_plugin(
    blood_pathogen_suite "PathogenSuite" "com.helgesverre.blood-dsp.pathogen-suite"
    4 "bloodptgn" "${BLOOD_REPO_ROOT}/build/m3/libpathogen_suite_core.a" 2
)
blood_add_plugin(
    blood_nineohnine "NineOhNine" "com.helgesverre.blood-dsp.nineohnine"
    5 "blood909" "${BLOOD_REPO_ROOT}/build/m4/libnineohnine_core.a" 1
)
blood_add_plugin(
    blood_spectral_afterimage "SpectralAfterimage" "com.helgesverre.blood-dsp.spectral-afterimage"
    6 "bloodspaf" "${BLOOD_REPO_ROOT}/build/m4/libspectral_afterimage_core.a" 1
)

add_custom_target(blood_all_plugins
    DEPENDS
        blood_gain_all
        blood_reverberb_all
        blood_threeohthree_all
        blood_pathogen_suite_all
        blood_nineohnine_all
        blood_spectral_afterimage_all
)
