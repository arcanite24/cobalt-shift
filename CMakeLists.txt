# Cobalt Shift - Forza Motorsport 3 (Xbox 360) on ShiftGlue
#
# Stage 0 reference build: the SDK's project template, with the boilerplate
# in cmake/rexglue.cmake (carried from Lavender Shift).

cmake_minimum_required(VERSION 3.25)
project(cobalt_shift LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The SDK adds -O3 -DNDEBUG for Release only inside its own directory, so the
# game's targets (the generated code above all) depend on
# CMAKE_CXX_FLAGS_RELEASE. That cache entry was found empty, and the generated
# code was compiled at -O0: .text 36 -> 103 MB, 44 % of instructions touching
# the stack, 2.5 -> 4.1 cores on the race grid (docs/BASELINE.md). Set it
# here so the build never depends on the cache.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    add_compile_options($<$<CONFIG:Release>:-O3> $<$<CONFIG:Release>:-DNDEBUG>
                        $<$<CONFIG:RelWithDebInfo>:-O2>)
endif()

# A linker map beside each binary (the SDK's DLLs included), so
# tools/sample_threads.ps1 can name the functions a thread spends its time in
# without debug info.
if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_link_options(-Wl,/MAP)
endif()

# Stage 0 is a measuring build (--perf_log_csv), as Pinyon and Lavender's are.
option(COBALT_SHIFT_PERF_COUNTERS "Compile ShiftGlue's per-frame perf counters" ON)
if(COBALT_SHIFT_PERF_COUNTERS)
    add_compile_definitions(REXGLUE_ENABLE_PERF_COUNTERS)
endif()

include(cmake/rexglue.cmake)

set(COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR "" CACHE PATH
    "Optional path to a sibling shift-engine checkout providing libs/forzatech_render")
if(NOT COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../shift-engine/libs/forzatech_render/include/shift/forzatech_render_api.h")
    get_filename_component(COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR
        "${CMAKE_CURRENT_SOURCE_DIR}/../shift-engine" ABSOLUTE)
endif()
if(COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR AND
   EXISTS "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_render/include/shift/forzatech_render_api.h")
    set(COBALT_SHIFT_HAS_FORZATECH_RENDER TRUE)
    if(WIN32)
        set(COBALT_SHIFT_FORZATECH_RENDER_DEFAULT_DLL
            "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/build/libs/forzatech_render/shift_forzatech_render.dll")
    elseif(ANDROID)
        set(COBALT_SHIFT_FORZATECH_RENDER_DEFAULT_DLL "libshift_forzatech_render.so")
    else()
        set(COBALT_SHIFT_FORZATECH_RENDER_DEFAULT_DLL
            "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/build/libs/forzatech_render/libshift_forzatech_render.so")
    endif()
    message(STATUS "ForzaTech native renderer bridge enabled: ${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}")
else()
    set(COBALT_SHIFT_HAS_FORZATECH_RENDER FALSE)
endif()

if(COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR AND
   EXISTS "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_audio/include/shift/forzatech_audio_api.h")
    set(COBALT_SHIFT_HAS_FORZATECH_AUDIO TRUE)
    if(WIN32)
        set(COBALT_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL
            "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/build/libs/forzatech_audio/shift_forzatech_audio.dll")
    elseif(ANDROID)
        set(COBALT_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL "libshift_forzatech_audio.so")
    else()
        set(COBALT_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL
            "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/build/libs/forzatech_audio/libshift_forzatech_audio.so")
    endif()
    message(STATUS "ForzaTech native audio bridge enabled: ${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}")
else()
    set(COBALT_SHIFT_HAS_FORZATECH_AUDIO FALSE)
endif()

set(COBALT_SHIFT_SOURCES
    src/main.cpp
    src/diagnostics.cpp
    src/diagnostics/session_overlay.cpp
    src/diagnostics/session_recorder.cpp
    src/fm3_render_test.cpp
    src/native_renderer/guest_output_renderer.cpp
    src/native_renderer/shader_capture.cpp
    src/native_renderer/forzatech_bridge/forzatech_bridge.cpp
    src/native_renderer/forzatech_bridge/parity_bundle_writer.cpp
    src/native_renderer/ui4_bridge/ui4_texture_registry.cpp
    src/native_renderer/ui4_bridge/ui4_command_recorder.cpp
    src/native_renderer/ui4_bridge/ui4_passive_hooks.cpp
    src/native_audio/forzatech_audio_bridge.cpp
    src/guest_native/guest_native.cpp
    src/guest_native/crt_math.cpp
    src/guest_native/lzx_decoder.cpp
    src/guest_native/fmod_output.cpp
    src/guest_native/fmod_dsp.cpp
    src/guest_native/audio_update.cpp
    src/guest_native/voice_chat.cpp
    src/guest_native/ui_update.cpp
    src/guest_native/ui4_passive_ppc_hooks.cpp
    src/guest_native/scene_cull.cpp
    src/utility_drive.cpp
    src/disc2_content.cpp
    src/lzx.cpp
    src/pad_script.cpp
    src/ring_wait.cpp
    src/frontend_rate.cpp
    src/render_rates.cpp
    src/ai_player.cpp
    src/frozen_grid.cpp
    src/crash_dump.cpp
    src/scene_size.cpp
    src/intro_skip.cpp
    src/race_intro_rate.cpp
    src/race_intro_skip.cpp
    src/fast_transitions.cpp
    src/frame_count.cpp
    src/menu_hooks.cpp
    src/config/host_config.cpp
    src/ui/bug_report_capture.cpp
    src/ui/png_writer.cpp
    src/ui/settings_menu.cpp
    src/ui/hostui/bitmap_font.cpp
    src/ui/hostui/fh1_archive.cpp
    src/ui/hostui/glyph_atlas.cpp
    src/ui/hostui/host_ui.cpp
    src/ui/hostui/menu.cpp
    src/ui/hostui/pad_glyphs.cpp
    src/ui/hostui/vector_font.cpp
    src/ui/hostui/xds_texture.cpp
)

if(WIN32)
    add_executable(cobalt_shift WIN32 ${COBALT_SHIFT_SOURCES})
elseif(ANDROID)
    # SDL's activity loads the game as libmain.so and calls its SDL_main; bind
    # weak generated PPC function calls locally instead of going through the PLT.
    add_library(cobalt_shift SHARED ${COBALT_SHIFT_SOURCES})
    set_target_properties(cobalt_shift PROPERTIES OUTPUT_NAME main)
    target_link_options(cobalt_shift PRIVATE -Wl,-Bsymbolic-functions)
else()
    add_executable(cobalt_shift ${COBALT_SHIFT_SOURCES})
endif()

target_include_directories(cobalt_shift PRIVATE "${COBALT_SHIFT_SDK_SOURCE_DIR}/thirdparty/imgui"
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(REXSDK_DIR)
    set_property(SOURCE "${REXGLUE_SHARE_DIR}/rex_app.cpp" APPEND PROPERTY
        INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}/rexglue-sdk/include")
endif()

# rexgpu-fh1 is ShiftGlue's Xenos (PM4) GPU plugin: the Stage 0 path.
rexglue_setup_target(cobalt_shift GPU_PLUGINS fh1)

if(COBALT_SHIFT_HAS_FORZATECH_RENDER)
    target_include_directories(cobalt_shift PRIVATE
        "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_render/include")
    target_compile_definitions(cobalt_shift PRIVATE
        COBALT_SHIFT_HAS_FORZATECH_RENDER=1
        COBALT_SHIFT_FORZATECH_RENDER_DEFAULT_DLL="${COBALT_SHIFT_FORZATECH_RENDER_DEFAULT_DLL}")
    if(WIN32 AND EXISTS "${COBALT_SHIFT_FORZATECH_RENDER_DEFAULT_DLL}")
        add_custom_target(cobalt_shift_stage_forzatech_render ALL
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${COBALT_SHIFT_FORZATECH_RENDER_DEFAULT_DLL}" "$<TARGET_FILE_DIR:cobalt_shift>"
            DEPENDS cobalt_shift "${COBALT_SHIFT_FORZATECH_RENDER_DEFAULT_DLL}"
            COMMENT "Staging shift_forzatech_render.dll beside cobalt_shift"
            VERBATIM)
    endif()
endif()
if(COBALT_SHIFT_HAS_FORZATECH_AUDIO)
    target_include_directories(cobalt_shift PRIVATE
        "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_audio/include")
    target_compile_definitions(cobalt_shift PRIVATE
        COBALT_SHIFT_HAS_FORZATECH_AUDIO=1
        COBALT_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL="${COBALT_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL}")
    if(WIN32 AND EXISTS "${COBALT_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL}")
        add_custom_target(cobalt_shift_stage_forzatech_audio ALL
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${COBALT_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL}" "$<TARGET_FILE_DIR:cobalt_shift>"
            DEPENDS cobalt_shift "${COBALT_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL}"
            COMMENT "Staging shift_forzatech_audio.dll beside cobalt_shift"
            VERBATIM)
    endif()
endif()

option(COBALT_SHIFT_BUILD_TESTS "Build Cobalt Shift host unit tests" ON)
if(COBALT_SHIFT_BUILD_TESTS AND NOT ANDROID)
    enable_testing()
    add_subdirectory(tests)
endif()
