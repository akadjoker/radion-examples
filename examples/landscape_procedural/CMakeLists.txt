add_executable(radion_demo_landscape_procedural main.cpp)
target_link_libraries(radion_demo_landscape_procedural PRIVATE radion_engine)
target_compile_definitions(radion_demo_landscape_procedural PRIVATE
    RADION_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

if(TARGET SDL2::SDL2main)
    target_link_libraries(radion_demo_landscape_procedural PRIVATE SDL2::SDL2main)
endif()
