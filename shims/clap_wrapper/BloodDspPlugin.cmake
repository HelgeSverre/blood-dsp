# Blood DSP — Reusable Plugin-Agnostic CMake Module (CLAP + VST3 + AUv2)
#
# Include this file from ANY Blood DSP plugin project to package a compiled Blood
# `staticlib` + generated profile header (`tools/gen_plugin_meta.py --emit-c-header`)
# into CLAP, VST3, and AUv2 bundles without editing anything in `shims/`.

function(blood_add_plugin TARGET_NAME OUTPUT_NAME BUNDLE_ID MANIFEST_HEADER RT_PREFIX CORE_LIB PLUGIN_COUNT)
    set(GUI_MODE "NONE")
    if (ARGC GREATER 7)
        set(GUI_MODE "${ARGV7}")
    endif()

    if (NOT EXISTS "${CORE_LIB}")
        message(FATAL_ERROR "Missing Blood core archive: ${CORE_LIB}")
    endif()
    if (NOT EXISTS "${MANIFEST_HEADER}")
        message(FATAL_ERROR "Missing generated profile header: ${MANIFEST_HEADER} (run tools/gen_plugin_meta.py --emit-c-header)")
    endif()

    set(IMPL_TARGET "${TARGET_NAME}_clap_impl")
    set(IMPL_SOURCES "${BLOOD_REPO_ROOT}/shims/clap_entry/clap_entry_shim.c")
    set(HAS_CANVAS OFF)
    if (GUI_MODE STREQUAL "CANVAS" OR GUI_MODE STREQUAL "CANVAS_KEY" OR GUI_MODE STREQUAL "CANVAS_HW_MIDI")
        set(HAS_CANVAS ON)
    endif()
    if (HAS_CANVAS)
        if (APPLE)
            list(APPEND IMPL_SOURCES
                "${BLOOD_REPO_ROOT}/shims/ui_native/blood_ui_macos.m"
                "${BLOOD_REPO_ROOT}/shims/ui_native/blood_ui_metal.m"
                "${BLOOD_REPO_ROOT}/shims/clap_entry/blood_clap_gui_macos.m"
            )
            if (GUI_MODE STREQUAL "CANVAS_HW_MIDI")
                list(APPEND IMPL_SOURCES
                    "${BLOOD_REPO_ROOT}/shims/midi_hw/blood_midi_hw_macos.m"
                )
            endif()
        elseif (WIN32)
            list(APPEND IMPL_SOURCES
                "${BLOOD_REPO_ROOT}/shims/ui_native/blood_ui_win32.cpp"
                "${BLOOD_REPO_ROOT}/shims/clap_entry/blood_clap_gui_win32.cpp"
            )
        elseif (UNIX)
            list(APPEND IMPL_SOURCES
                "${BLOOD_REPO_ROOT}/shims/ui_native/blood_ui_linux.c"
                "${BLOOD_REPO_ROOT}/shims/clap_entry/blood_clap_gui_linux.c"
            )
        endif()
    endif()

    add_library(${IMPL_TARGET} STATIC ${IMPL_SOURCES})
    target_compile_definitions(${IMPL_TARGET} PRIVATE
        BLOOD_PLUGIN_MANIFEST_HEADER="${MANIFEST_HEADER}"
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
    # Plugin-embedded UI assets: `tools/embed_assets.py <gen>/assets/<slug>/blood_plugin_assets.h
    # plugin.json`, next to `<gen>/<slug>_profile.h`. The canvas backends pick the header up
    # through `__has_include`, so plugins without it simply embed nothing.
    get_filename_component(BLOOD_PROFILE_DIR "${MANIFEST_HEADER}" DIRECTORY)
    get_filename_component(BLOOD_PROFILE_NAME "${MANIFEST_HEADER}" NAME)
    string(REGEX REPLACE "_profile\\.h$" "" BLOOD_PLUGIN_SLUG "${BLOOD_PROFILE_NAME}")
    set(BLOOD_PLUGIN_ASSET_DIR "${BLOOD_PROFILE_DIR}/assets/${BLOOD_PLUGIN_SLUG}")
    if (HAS_CANVAS AND EXISTS "${BLOOD_PLUGIN_ASSET_DIR}/blood_plugin_assets.h")
        target_include_directories(${IMPL_TARGET} BEFORE PRIVATE "${BLOOD_PLUGIN_ASSET_DIR}")
    endif()
    if (APPLE)
        target_link_libraries(${IMPL_TARGET} PUBLIC pthread m)
        if (HAS_CANVAS)
            target_compile_definitions(${IMPL_TARGET} PRIVATE
                BLOOD_CLAP_HAS_CANVAS_GUI=1
                BLOOD_UI_METAL=1
            )
            target_include_directories(${IMPL_TARGET} PRIVATE
                "${BLOOD_GEN_DIR}"
                "${BLOOD_REPO_ROOT}/shims/ui_native"
            )
            set_source_files_properties(
                "${BLOOD_REPO_ROOT}/shims/ui_native/blood_ui_macos.m"
                "${BLOOD_REPO_ROOT}/shims/ui_native/blood_ui_metal.m"
                "${BLOOD_REPO_ROOT}/shims/clap_entry/blood_clap_gui_macos.m"
                PROPERTIES COMPILE_OPTIONS "-fobjc-arc"
            )
            target_link_libraries(${IMPL_TARGET} PUBLIC
                "-framework Cocoa"
                "-framework CoreGraphics"
                "-framework CoreText"
                "-framework Metal"
                "-framework QuartzCore"
                "-framework ImageIO"
            )
            if (GUI_MODE STREQUAL "CANVAS_KEY")
                target_compile_definitions(${IMPL_TARGET} PRIVATE BLOOD_UI_KEY_INPUT=1)
            endif()
            if (GUI_MODE STREQUAL "CANVAS_HW_MIDI")
                target_compile_definitions(${IMPL_TARGET} PRIVATE
                    BLOOD_UI_KEY_INPUT=1
                    BLOOD_PLUGIN_HW_MIDI=1
                )
                target_include_directories(${IMPL_TARGET} PRIVATE
                    "${BLOOD_REPO_ROOT}/shims/midi_hw"
                )
                set_source_files_properties(
                    "${BLOOD_REPO_ROOT}/shims/midi_hw/blood_midi_hw_macos.m"
                    PROPERTIES COMPILE_OPTIONS "-fobjc-arc"
                )
                target_link_libraries(${IMPL_TARGET} PUBLIC
                    "-framework CoreMIDI"
                    "-framework CoreFoundation"
                    "-framework UniformTypeIdentifiers"
                )
            endif()
        endif()
    elseif (WIN32)
        if (HAS_CANVAS)
            target_compile_definitions(${IMPL_TARGET} PRIVATE BLOOD_CLAP_HAS_CANVAS_GUI=1)
            target_include_directories(${IMPL_TARGET} PRIVATE
                "${BLOOD_GEN_DIR}"
                "${BLOOD_REPO_ROOT}/shims/ui_native"
            )
            target_link_libraries(${IMPL_TARGET} PUBLIC d2d1 dwrite windowscodecs ole32 user32 gdi32 shell32 comdlg32 uuid)
            if (GUI_MODE STREQUAL "CANVAS_KEY")
                target_compile_definitions(${IMPL_TARGET} PRIVATE BLOOD_UI_KEY_INPUT=1)
            endif()
            if (GUI_MODE STREQUAL "CANVAS_HW_MIDI")
                target_compile_definitions(${IMPL_TARGET} PRIVATE
                    BLOOD_UI_KEY_INPUT=1
                    BLOOD_PLUGIN_HW_MIDI=1
                )
                target_include_directories(${IMPL_TARGET} PRIVATE "${BLOOD_REPO_ROOT}/shims/midi_hw")
                target_link_libraries(${IMPL_TARGET} PUBLIC winmm)
            endif()
        endif()
    elseif (UNIX)
        target_link_libraries(${IMPL_TARGET} PUBLIC pthread m dl)
        if (HAS_CANVAS)
            find_package(PkgConfig REQUIRED)
            pkg_check_modules(BLOOD_LINUX_GUI REQUIRED x11 cairo pangocairo fontconfig)
            target_compile_definitions(${IMPL_TARGET} PRIVATE BLOOD_CLAP_HAS_CANVAS_GUI=1)
            target_include_directories(${IMPL_TARGET} PRIVATE
                "${BLOOD_GEN_DIR}"
                "${BLOOD_REPO_ROOT}/shims/ui_native"
                ${BLOOD_LINUX_GUI_INCLUDE_DIRS}
            )
            target_link_libraries(${IMPL_TARGET} PUBLIC ${BLOOD_LINUX_GUI_LIBRARIES})
            if (GUI_MODE STREQUAL "CANVAS_KEY")
                target_compile_definitions(${IMPL_TARGET} PRIVATE BLOOD_UI_KEY_INPUT=1)
            endif()
            if (GUI_MODE STREQUAL "CANVAS_HW_MIDI")
                target_compile_definitions(${IMPL_TARGET} PRIVATE
                    BLOOD_UI_KEY_INPUT=1
                    BLOOD_PLUGIN_HW_MIDI=1
                )
                target_include_directories(${IMPL_TARGET} PRIVATE "${BLOOD_REPO_ROOT}/shims/midi_hw")
            endif()
            # GLib/GObject/Pango register static process-global types and must never be unloaded by host dlclose()
            target_link_options(${IMPL_TARGET} INTERFACE "-Wl,-z,nodelete")
        endif()
    endif()

    set(BLOOD_FORMATS CLAP VST3)
    if (APPLE)
        list(APPEND BLOOD_FORMATS AUV2)
    endif()

    make_clapfirst_plugins(
        TARGET_NAME ${TARGET_NAME}
        IMPL_TARGET ${IMPL_TARGET}
        OUTPUT_NAME "${OUTPUT_NAME}"
        ENTRY_SOURCE "${BLOOD_REPO_ROOT}/shims/clap_wrapper/gain_clap_entry.cpp"
        BUNDLE_IDENTIFIER "${BUNDLE_ID}"
        BUNDLE_VERSION "${PROJECT_VERSION}"
        COPY_AFTER_BUILD FALSE
        PLUGIN_FORMATS ${BLOOD_FORMATS}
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
