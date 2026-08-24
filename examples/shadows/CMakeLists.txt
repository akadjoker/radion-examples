add_executable(radion_demo_shadows main.cpp)
target_link_libraries(radion_demo_shadows PRIVATE radion_engine)
target_compile_definitions(radion_demo_shadows PRIVATE
    RADION_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)
target_include_directories(radion_demo_shadows PRIVATE
    ${PROJECT_SOURCE_DIR}/runtime/render/src)

if(TARGET SDL2::SDL2main)
    target_link_libraries(radion_demo_shadows PRIVATE SDL2::SDL2main)
endif()
