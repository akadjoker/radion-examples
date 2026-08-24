add_executable(radion_demo_scene_animation_test main.cpp)
target_link_libraries(radion_demo_scene_animation_test PRIVATE radion_engine)
target_compile_definitions(radion_demo_scene_animation_test PRIVATE
    RADION_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

target_include_directories(radion_demo_scene_animation_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

if(TARGET SDL2::SDL2main)
    target_link_libraries(radion_demo_scene_animation_test PRIVATE SDL2::SDL2main)
endif()

if(WIN32)
    add_custom_command(TARGET radion_demo_scene_animation_test POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_RUNTIME_DLLS:radion_demo_scene_animation_test>
            $<TARGET_FILE_DIR:radion_demo_scene_animation_test>
        COMMAND_EXPAND_LISTS
        COMMENT "Copying runtime DLLs"
    )
endif()
