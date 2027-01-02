add_executable(bridge_view_policy_tests
    bridge_view_policy_tests.cpp
)
target_include_directories(bridge_view_policy_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
add_test(NAME bridge_view_policy_tests COMMAND bridge_view_policy_tests)

add_executable(coherent_pose_tests
    coherent_pose_tests.cpp
)
target_include_directories(coherent_pose_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
add_test(NAME coherent_pose_tests COMMAND coherent_pose_tests)

add_executable(readable_page_cache_tests
    readable_page_cache_tests.cpp
)
target_include_directories(readable_page_cache_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
add_test(NAME readable_page_cache_tests COMMAND readable_page_cache_tests)

add_executable(fm3_symbols_tests
    fm3_symbols_tests.cpp
)
target_compile_definitions(fm3_symbols_tests PRIVATE
    COBALT_SYMBOLS_PATH="${CMAKE_SOURCE_DIR}/config/mod/fm3-symbols.toml"
)
add_test(NAME fm3_symbols_tests COMMAND fm3_symbols_tests)

if(COBALT_SHIFT_HAS_FORZATECH_RENDER)
    add_executable(fm3_auth_lighting_tests
        fm3_auth_lighting_tests.cpp
    )
    target_include_directories(fm3_auth_lighting_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
        "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_render/include"
    )
    add_test(NAME fm3_auth_lighting_tests COMMAND fm3_auth_lighting_tests)

    add_executable(fm3_world_oids_tests
        fm3_world_oids_tests.cpp
    )
    target_include_directories(fm3_world_oids_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
        "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_render/include"
    )
    add_test(NAME fm3_world_oids_tests COMMAND fm3_world_oids_tests)

    add_executable(fm3_car_c4_tests
        fm3_car_c4_tests.cpp
    )
    target_include_directories(fm3_car_c4_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
        "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_render/include"
    )
    add_test(NAME fm3_car_c4_tests COMMAND fm3_car_c4_tests)

    add_executable(fm3_vfx_c5_tests
        fm3_vfx_c5_tests.cpp
    )
    target_include_directories(fm3_vfx_c5_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
        "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_render/include"
    )
    target_compile_definitions(fm3_vfx_c5_tests PRIVATE
        COBALT_SCENE_CULL_PATH="${CMAKE_SOURCE_DIR}/src/guest_native/scene_cull.cpp"
    )
    add_test(NAME fm3_vfx_c5_tests COMMAND fm3_vfx_c5_tests)

    add_executable(fm3_hud_c6_tests
        fm3_hud_c6_tests.cpp
    )
    target_include_directories(fm3_hud_c6_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
        "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_render/include"
    )
    target_compile_definitions(fm3_hud_c6_tests PRIVATE
        COBALT_BRIDGE_CPP_PATH="${CMAKE_SOURCE_DIR}/src/native_renderer/forzatech_bridge/forzatech_bridge.cpp"
    )
    add_test(NAME fm3_hud_c6_tests COMMAND fm3_hud_c6_tests)

    add_executable(fm3_showroom_steer_tests
        fm3_showroom_steer_tests.cpp
    )
    target_include_directories(fm3_showroom_steer_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
        "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_render/include"
    )
    target_compile_definitions(fm3_showroom_steer_tests PRIVATE
        COBALT_BRIDGE_CPP_PATH="${CMAKE_SOURCE_DIR}/src/native_renderer/forzatech_bridge/forzatech_bridge.cpp"
    )
    add_test(NAME fm3_showroom_steer_tests COMMAND fm3_showroom_steer_tests)
endif()

if(COBALT_SHIFT_HAS_FORZATECH_AUDIO)
    add_executable(fm3_audio_c7_tests
        fm3_audio_c7_tests.cpp
    )
    target_include_directories(fm3_audio_c7_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
        "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_audio/include"
    )
    target_compile_definitions(fm3_audio_c7_tests PRIVATE
        COBALT_AUDIO_BRIDGE_CPP_PATH="${CMAKE_SOURCE_DIR}/src/native_audio/forzatech_audio_bridge.cpp"
        COBALT_FMOD_OUTPUT_CPP_PATH="${CMAKE_SOURCE_DIR}/src/guest_native/fmod_output.cpp"
    )
    add_test(NAME fm3_audio_c7_tests COMMAND fm3_audio_c7_tests)
endif()

add_executable(fm3_c8_promotion_tests
    fm3_c8_promotion_tests.cpp
)
target_include_directories(fm3_c8_promotion_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
add_test(NAME fm3_c8_promotion_tests COMMAND fm3_c8_promotion_tests)

add_executable(fm3_ui4_bridge_tests
    fm3_ui4_bridge_tests.cpp
    "${CMAKE_SOURCE_DIR}/src/native_renderer/ui4_bridge/ui4_texture_registry.cpp"
    "${CMAKE_SOURCE_DIR}/src/native_renderer/ui4_bridge/ui4_command_recorder.cpp"
    "${CMAKE_SOURCE_DIR}/src/native_renderer/ui4_bridge/ui4_passive_hooks.cpp"
)
target_include_directories(fm3_ui4_bridge_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
if(COBALT_SHIFT_HAS_FORZATECH_RENDER)
    target_include_directories(fm3_ui4_bridge_tests PRIVATE
        "${COBALT_SHIFT_FORZATECH_RENDER_SOURCE_DIR}/libs/forzatech_render/include"
    )
    target_compile_definitions(fm3_ui4_bridge_tests PRIVATE COBALT_SHIFT_HAS_FORZATECH_RENDER=1)
endif()
target_link_libraries(fm3_ui4_bridge_tests PRIVATE rexcore)
add_test(NAME fm3_ui4_bridge_tests COMMAND fm3_ui4_bridge_tests)

add_executable(session_recorder_test
    session_recorder_test.cpp
    "${CMAKE_SOURCE_DIR}/src/diagnostics/session_recorder.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/png_writer.cpp"
)
target_include_directories(session_recorder_test PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_compile_definitions(session_recorder_test PRIVATE
    COBALT_BRIDGE_CPP_PATH="${CMAKE_SOURCE_DIR}/src/native_renderer/forzatech_bridge/forzatech_bridge.cpp"
    COBALT_AUDIO_BRIDGE_CPP_PATH="${CMAKE_SOURCE_DIR}/src/native_audio/forzatech_audio_bridge.cpp"
    COBALT_FMOD_OUTPUT_CPP_PATH="${CMAKE_SOURCE_DIR}/src/guest_native/fmod_output.cpp"
)
add_test(NAME session_recorder_test COMMAND session_recorder_test)
