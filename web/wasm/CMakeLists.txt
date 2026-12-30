cmake_minimum_required(VERSION 3.20)
project(bubblegun_web LANGUAGES CXX)

if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "Build this with emcmake (see build.sh)")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# zlib comes from Emscripten's own ports. The exceptions are the browser's own.
set(WEB_FLAGS "-fwasm-exceptions" "-sUSE_ZLIB=1")
add_compile_options(${WEB_FLAGS})

# Only the detection library: no CLI (argparse) and no GFA file reader (zlib).
set(BUBBLEGUN_BUILD_CLI OFF CACHE BOOL "" FORCE)
set(BUBBLEGUN_WITH_GFA_READER OFF CACHE BOOL "" FORCE)
add_subdirectory(../.. bubblegun2)

add_executable(bubblegun-web bindings.cpp gfa_index.cpp bubble_cut.cpp)
target_link_libraries(bubblegun-web PRIVATE bubblegun)
target_compile_options(bubblegun-web PRIVATE -O3 -Wall -Wextra -Wpedantic)
target_link_options(bubblegun-web PRIVATE
    -O3
    ${WEB_FLAGS}
    "-sALLOW_MEMORY_GROWTH=1"
    "-sMAXIMUM_MEMORY=4GB"
    "-sSTACK_SIZE=1MB"
    "-sMODULARIZE=1"
    "-sEXPORT_ES6=1"
    "-sEXPORT_NAME=createBubbleGun"
    # node is for the tests.
    "-sENVIRONMENT=web,worker,node"
    # No eval, so that the page can forbid it.
    "-sDYNAMIC_EXECUTION=0"
    -lembind
)
set_target_properties(bubblegun-web PROPERTIES OUTPUT_NAME bubblegun SUFFIX ".js")
