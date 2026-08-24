add_executable(radion_demo_ai_squad main.cpp)
target_link_libraries(radion_demo_ai_squad PRIVATE radion_engine radion_ai)
target_compile_definitions(radion_demo_ai_squad PRIVATE
    RADION_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

# common.h lives next to main.cpp - copied from examples/template.
target_include_directories(radion_demo_ai_squad PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

if(TARGET SDL2::SDL2main)
    target_link_libraries(radion_demo_ai_squad PRIVATE SDL2::SDL2main)
endif()

if(WIN32)
    add_custom_command(TARGET radion_demo_ai_squad POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_RUNTIME_DLLS:radion_demo_ai_squad>
            $<TARGET_FILE_DIR:radion_demo_ai_squad>
        COMMAND_EXPAND_LISTS
        COMMENT "Copying runtime DLLs"
    )
endif()
