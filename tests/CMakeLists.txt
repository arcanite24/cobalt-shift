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
    )
    add_test(NAME fm3_audio_c7_tests COMMAND fm3_audio_c7_tests)
endif()

add_executable(fm3_c8_promotion_tests
    fm3_c8_promotion_tests.cpp
)
target_include_directories(fm3_c8_promotion_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_compile_definitions(fm3_c8_promotion_tests PRIVATE
    COBALT_BRIDGE_CPP_PATH="${CMAKE_SOURCE_DIR}/src/native_renderer/forzatech_bridge/forzatech_bridge.cpp"
    COBALT_APP_H_PATH="${CMAKE_SOURCE_DIR}/src/cobalt_shift_app.h"
)
add_test(NAME fm3_c8_promotion_tests COMMAND fm3_c8_promotion_tests)
