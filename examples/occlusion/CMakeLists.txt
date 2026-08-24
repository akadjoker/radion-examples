add_executable(radion_demo_occlusion main.cpp)
target_link_libraries(radion_demo_occlusion PRIVATE radion_engine)
target_compile_definitions(radion_demo_occlusion PRIVATE
    RADION_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

# common.h lives next to main.cpp, so copying this folder gives the new demo
# the shared panels too - see the header for what it offers.
target_include_directories(radion_demo_occlusion PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

if(TARGET SDL2::SDL2main)
    target_link_libraries(radion_demo_occlusion PRIVATE SDL2::SDL2main)
endif()

if(WIN32)
    add_custom_command(TARGET radion_demo_occlusion POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_RUNTIME_DLLS:radion_demo_occlusion>
            $<TARGET_FILE_DIR:radion_demo_occlusion>
        COMMAND_EXPAND_LISTS
        COMMENT "Copying runtime DLLs"
    )
endif()
