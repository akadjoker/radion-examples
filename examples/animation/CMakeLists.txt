add_executable(radion_demo_animation main.cpp)
target_link_libraries(radion_demo_animation PRIVATE radion_engine)
target_compile_definitions(radion_demo_animation PRIVATE
    RADION_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
    OGRE_SINBAD_DIR="/media/projectos/projects/cpp/engines/Ogre/ogre-1.12.0/Samples/Media/packs/Sinbad"
)
target_include_directories(radion_demo_animation PRIVATE
    ${PROJECT_SOURCE_DIR}/runtime/render/src)

if(TARGET SDL2::SDL2main)
    target_link_libraries(radion_demo_animation PRIVATE SDL2::SDL2main)
endif()
