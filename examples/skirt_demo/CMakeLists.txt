add_executable(radion_demo_skirt main.cpp)
target_link_libraries(radion_demo_skirt PRIVATE radion_engine radion_physics)
target_compile_definitions(radion_demo_skirt PRIVATE
    RADION_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)
target_include_directories(radion_demo_skirt PRIVATE
    ${PROJECT_SOURCE_DIR}/runtime/render/src)

if(TARGET SDL2::SDL2main)
    target_link_libraries(radion_demo_skirt PRIVATE SDL2::SDL2main)
endif()

if(WIN32)
    add_custom_command(TARGET radion_demo_skirt POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_RUNTIME_DLLS:radion_demo_skirt>
            $<TARGET_FILE_DIR:radion_demo_skirt>
        COMMAND_EXPAND_LISTS
        COMMENT "Copying runtime DLLs"
    )
endif()
