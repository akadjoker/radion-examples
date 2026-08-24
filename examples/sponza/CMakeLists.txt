add_executable(radion_demo_sponza main.cpp)
target_link_libraries(radion_demo_sponza PRIVATE radion_engine radion_physics)
target_compile_definitions(radion_demo_sponza PRIVATE
    RADION_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

if(TARGET SDL2::SDL2main)
    target_link_libraries(radion_demo_sponza PRIVATE SDL2::SDL2main)
endif()
