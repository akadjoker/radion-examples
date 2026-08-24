cmake_minimum_required(VERSION 3.16)
project(radion_examples LANGUAGES CXX)

# The engine lives in its own repository. Point RADION_DIR at a checkout of
# it, or clone it next to this one and the default below finds it.
set(RADION_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../Radion" CACHE PATH
    "Path to a Radion engine checkout")

if(NOT EXISTS "${RADION_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "Radion not found at ${RADION_DIR}.\n"
        "Clone https://github.com/akadjoker/Radion next to this repository, "
        "or configure with -DRADION_DIR=/path/to/Radion")
endif()

add_subdirectory(${RADION_DIR} ${CMAKE_BINARY_DIR}/radion)

add_subdirectory(examples)
add_subdirectory(runner)
