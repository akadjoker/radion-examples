add_executable(radion_demo_billboard_text3d main.cpp)
target_link_libraries(radion_demo_billboard_text3d PRIVATE radion_engine)
target_compile_definitions(radion_demo_billboard_text3d PRIVATE
    RADION_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

if(TARGET SDL2::SDL2main)
    target_link_libraries(radion_demo_billboard_text3d PRIVATE SDL2::SDL2main)
endif()

if(WIN32)
    add_custom_command(TARGET radion_demo_billboard_text3d POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_RUNTIME_DLLS:radion_demo_billboard_text3d>
            $<TARGET_FILE_DIR:radion_demo_billboard_text3d>
        COMMAND_EXPAND_LISTS
        COMMENT "Copying runtime DLLs"
    )
endif()
