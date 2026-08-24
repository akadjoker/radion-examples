add_executable(radion_demo_bistro main.cpp)
target_link_libraries(radion_demo_bistro PRIVATE radion_engine radion_physics)
target_compile_definitions(radion_demo_bistro PRIVATE
    RADION_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
    BISTRO_ASSET_DIR="/media/projectos/assets/bistro"
)

if(TARGET SDL2::SDL2main)
    target_link_libraries(radion_demo_bistro PRIVATE SDL2::SDL2main)
endif()
