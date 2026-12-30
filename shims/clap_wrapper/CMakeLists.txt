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

# Workspace reference examples (each driven purely by its own `plugin.json` manifest)
blood_add_plugin(
    blood_gain "Gain" "com.helgesverre.blood-dsp.gain"
    "${BLOOD_GEN_DIR}/gain_profile.h" "bloodgain" "${BLOOD_REPO_ROOT}/build/core/libgain_core.a" 1
)
blood_add_plugin(
    blood_reverberb "Reverberb" "com.helgesverre.blood-dsp.reverberb"
    "${BLOOD_GEN_DIR}/reverberb_profile.h" "bloodrvrb" "${BLOOD_REPO_ROOT}/build/core/libreverberb_core.a" 1 "CANVAS"
)
blood_add_plugin(
    blood_pathogen_suite "PathogenSuite" "com.helgesverre.blood-dsp.pathogen-suite"
    "${BLOOD_GEN_DIR}/pathogen_suite_profile.h" "bloodptgn" "${BLOOD_REPO_ROOT}/build/core/libpathogen_suite_core.a" 2 "CANVAS"
)
blood_add_plugin(
    blood_nineohnine "NineOhNine" "com.helgesverre.blood-dsp.nineohnine"
    "${BLOOD_GEN_DIR}/nineohnine_profile.h" "blood909" "${BLOOD_REPO_ROOT}/build/core/libnineohnine_core.a" 1 "CANVAS"
)
blood_add_plugin(
    blood_spectral_afterimage "SpectralAfterimage" "com.helgesverre.blood-dsp.spectral-afterimage"
    "${BLOOD_GEN_DIR}/spectral_afterimage_profile.h" "bloodspaf" "${BLOOD_REPO_ROOT}/build/core/libspectral_afterimage_core.a" 1 "CANVAS"
)
blood_add_plugin(
    blood_awakth "Awakth" "com.helgesverre.blood-dsp.awakth"
    "${BLOOD_GEN_DIR}/awakth_profile.h" "bloodawkt" "${BLOOD_REPO_ROOT}/build/core/libawakth_core.a" 1 "CANVAS"
)
blood_add_plugin(
    blood_jt4000_editor "JT4000Editor" "com.helgesverre.blood-dsp.jt4000-editor"
    "${BLOOD_GEN_DIR}/jt4000_editor_profile.h" "bloodjt4k" "${BLOOD_REPO_ROOT}/build/core/libjt4000_editor_core.a" 1 "CANVAS_HW_MIDI"
)
blood_add_plugin(
    blood_bloody "Bloody" "com.helgesverre.blood-dsp.bloody"
    "${BLOOD_GEN_DIR}/bloody_profile.h" "bloodbdy" "${BLOOD_REPO_ROOT}/build/core/libbloody_core.a" 1 "CANVAS_KEY"
)
blood_add_plugin(
    blood_rack "Rack" "com.helgesverre.blood-dsp.rack"
    "${BLOOD_GEN_DIR}/rack_profile.h" "bloodrack" "${BLOOD_REPO_ROOT}/build/core/librack_core.a" 1 "CANVAS_KEY"
)
blood_add_plugin(
    blood_blood_sausage "BloodSausage" "com.helgesverre.blood-dsp.blood-sausage"
    "${BLOOD_GEN_DIR}/blood_sausage_profile.h" "bloodsaus" "${BLOOD_REPO_ROOT}/build/core/libblood_sausage_core.a" 1 "CANVAS"
)
blood_add_plugin(
    blood_post "Post" "com.helgesverre.blood-dsp.post"
    "${BLOOD_GEN_DIR}/post_profile.h" "bloodpost" "${BLOOD_REPO_ROOT}/build/core/libpost_core.a" 1 "CANVAS_KEY"
)
blood_add_plugin(
    blood_vitriol "Vitriol" "com.helgesverre.blood-dsp.vitriol"
    "${BLOOD_GEN_DIR}/vitriol_profile.h" "bloodvitr" "${BLOOD_REPO_ROOT}/build/core/libvitriol_core.a" 1 "CANVAS_KEY"
)
blood_add_plugin(
    blood_tourniquet "Tourniquet" "com.helgesverre.blood-dsp.tourniquet"
    "${BLOOD_GEN_DIR}/tourniquet_profile.h" "bloodtrnq" "${BLOOD_REPO_ROOT}/build/core/libtourniquet_core.a" 1 "CANVAS_KEY"
)
blood_add_plugin(
    blood_relapse "Relapse" "com.helgesverre.blood-dsp.relapse"
    "${BLOOD_GEN_DIR}/relapse_profile.h" "bloodrlps" "${BLOOD_REPO_ROOT}/build/core/librelapse_core.a" 1 "CANVAS_KEY"
)
blood_add_plugin(
    blood_biopsy "Biopsy" "com.helgesverre.blood-dsp.biopsy"
    "${BLOOD_GEN_DIR}/biopsy_profile.h" "bloodbpsy" "${BLOOD_REPO_ROOT}/build/core/libbiopsy_core.a" 1 "CANVAS_KEY"
)

add_custom_target(blood_all_plugins
    DEPENDS
        blood_gain_all
        blood_reverberb_all
        blood_pathogen_suite_all
        blood_nineohnine_all
        blood_spectral_afterimage_all
        blood_awakth_all
        blood_jt4000_editor_all
        blood_bloody_all
        blood_rack_all
        blood_blood_sausage_all
        blood_post_all
        blood_vitriol_all
        blood_tourniquet_all
        blood_relapse_all
        blood_biopsy_all
)
