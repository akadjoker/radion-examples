add_executable(radion_demo_vegetation main.cpp)
target_link_libraries(radion_demo_vegetation PRIVATE radion_engine)
target_compile_definitions(radion_demo_vegetation PRIVATE
    RADION_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
)

if(TARGET SDL2::SDL2main)
    target_link_libraries(radion_demo_vegetation PRIVATE SDL2::SDL2main)
endif()
