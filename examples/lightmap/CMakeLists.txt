add_executable(radion_demo_lightmap main.cpp)
target_link_libraries(radion_demo_lightmap PRIVATE radion_engine)
target_compile_definitions(radion_demo_lightmap PRIVATE
    RADION_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

if(TARGET SDL2::SDL2main)
    target_link_libraries(radion_demo_lightmap PRIVATE SDL2::SDL2main)
endif()
