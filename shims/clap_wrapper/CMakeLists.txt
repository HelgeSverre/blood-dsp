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
set(BLOOD_GEN_DIR "${BLOOD_REPO_ROOT}/build/gen" CACHE PATH "Generated plugin profile header directory")

add_library(clap INTERFACE)
target_include_directories(clap INTERFACE "${BLOOD_REPO_ROOT}/shims/vendor/clap/include")

add_subdirectory("${BLOOD_REPO_ROOT}/build/deps/clap-wrapper" "${CMAKE_BINARY_DIR}/clap-wrapper" EXCLUDE_FROM_ALL)

include("${CMAKE_CURRENT_SOURCE_DIR}/BloodDspPlugin.cmake")

# The reference examples come from the registry (examples/examples.json): one wrapper target per
# bundled example, driven by its generated profile header. Probes ("dev": true) are skipped.
set(BLOOD_EXAMPLES_JSON "${BLOOD_REPO_ROOT}/examples/examples.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${BLOOD_EXAMPLES_JSON}")
file(READ "${BLOOD_EXAMPLES_JSON}" BLOOD_EXAMPLES)
string(JSON BLOOD_EXAMPLE_COUNT LENGTH "${BLOOD_EXAMPLES}" examples)
math(EXPR BLOOD_EXAMPLE_LAST "${BLOOD_EXAMPLE_COUNT} - 1")
set(BLOOD_ALL_PLUGIN_TARGETS "")
foreach(i RANGE ${BLOOD_EXAMPLE_LAST})
    string(JSON ex_dev ERROR_VARIABLE ex_err GET "${BLOOD_EXAMPLES}" examples ${i} dev)
    if (ex_dev STREQUAL "ON" OR ex_dev STREQUAL "true")
        continue()
    endif()
    string(JSON ex_slug GET "${BLOOD_EXAMPLES}" examples ${i} slug)
    string(JSON ex_bundle GET "${BLOOD_EXAMPLES}" examples ${i} bundle)
    string(JSON ex_pfx GET "${BLOOD_EXAMPLES}" examples ${i} rt_prefix)
    string(JSON ex_ui GET "${BLOOD_EXAMPLES}" examples ${i} ui)
    string(JSON ex_count LENGTH "${BLOOD_EXAMPLES}" examples ${i} plugins)
    string(REPLACE "_" "-" ex_id "${ex_slug}")
    string(TOUPPER "${ex_ui}" ex_mode)
    set(ex_args
        blood_${ex_slug} "${ex_bundle}" "com.helgesverre.blood-dsp.${ex_id}"
        "${BLOOD_GEN_DIR}/${ex_slug}_profile.h" "${ex_pfx}" "${BLOOD_REPO_ROOT}/build/core/lib${ex_slug}_core.a" ${ex_count}
    )
    if (NOT ex_mode STREQUAL "NONE")
        list(APPEND ex_args "${ex_mode}")
    endif()
    blood_add_plugin(${ex_args})
    list(APPEND BLOOD_ALL_PLUGIN_TARGETS blood_${ex_slug}_all)
endforeach()

add_custom_target(blood_all_plugins DEPENDS ${BLOOD_ALL_PLUGIN_TARGETS})
