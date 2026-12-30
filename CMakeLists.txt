cmake_minimum_required(VERSION 3.20)
project(bubblegun_cpp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(BUBBLEGUN_BUILD_CLI "Build the bubblegun_cpp command-line tool" ON)
option(BUBBLEGUN_WITH_GFA_READER "Read GFA files (needs zlib); off leaves only PackedGraph::from_edges" ON)
option(BUBBLEGUN_WITH_LIBDEFLATE "Decompress bgzip files with libdeflate instead of zlib (faster)" OFF)
option(BUBBLEGUN_BUILD_TESTS "Build the tests (run them with ctest)" OFF)
option(BUBBLEGUN_WITH_GFAIDX "Extract bubbles from gfaidx-indexed graphs and find those of a region (needs an installed gfaidx)" OFF)

if(BUBBLEGUN_BUILD_CLI AND NOT BUBBLEGUN_WITH_GFA_READER)
    message(FATAL_ERROR "BUBBLEGUN_BUILD_CLI needs BUBBLEGUN_WITH_GFA_READER")
endif()

add_library(bubblegun STATIC
    src/bubbles/bubbles.cpp
    src/bubbles/regions.cpp
    src/bchains/bchains.cpp
    src/graph/node_names.cpp
    src/graph/packed_graph.cpp
)

target_include_directories(bubblegun
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_options(bubblegun
    PRIVATE
        -O3
        -Wall
        -Wextra
        -Wpedantic
)

if(BUBBLEGUN_WITH_GFA_READER)
    find_package(ZLIB REQUIRED)
    target_sources(bubblegun
        PRIVATE
            src/fs/ChunkSource.cpp
            src/fs/Reader.cpp
            src/fs/gfa_line_parsers.cpp
            src/graph/packed_graph_gfa.cpp
            src/ordered/ordered_gfa.cpp
            src/bubble_index/layout.cpp
            src/bubble_index/bubble_file.cpp
            src/bubble_index/build_index.cpp
    )
    target_compile_definitions(bubblegun PUBLIC BUBBLEGUN_WITH_GFA_READER)
    target_link_libraries(bubblegun PUBLIC ZLIB::ZLIB)
    find_package(Threads)
    if(Threads_FOUND)
        target_link_libraries(bubblegun PUBLIC Threads::Threads)
    endif()
    if(BUBBLEGUN_WITH_LIBDEFLATE)
        find_path(LIBDEFLATE_INCLUDE_DIR libdeflate.h REQUIRED)
        find_library(LIBDEFLATE_LIBRARY deflate REQUIRED)
        target_compile_definitions(bubblegun PRIVATE BUBBLEGUN_WITH_LIBDEFLATE)
        target_include_directories(bubblegun PRIVATE ${LIBDEFLATE_INCLUDE_DIR})
        target_link_libraries(bubblegun PRIVATE ${LIBDEFLATE_LIBRARY})
    endif()
endif()

if(BUBBLEGUN_WITH_GFAIDX)
    if(NOT BUBBLEGUN_WITH_GFA_READER)
        message(FATAL_ERROR "BUBBLEGUN_WITH_GFAIDX needs BUBBLEGUN_WITH_GFA_READER")
    endif()
    find_package(gfaidx CONFIG REQUIRED)
    target_sources(bubblegun PRIVATE src/indexed/indexed_bubbles.cpp src/bubble_index/extract.cpp)
    target_compile_definitions(bubblegun PUBLIC BUBBLEGUN_WITH_GFAIDX)
    target_link_libraries(bubblegun PUBLIC gfaidx::gfaidx)
endif()

if(BUBBLEGUN_BUILD_CLI)
    set(ARGPARSE_SUBMODULE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/argparse")

    if(NOT EXISTS "${ARGPARSE_SUBMODULE_DIR}/CMakeLists.txt")
        message(FATAL_ERROR
            "Could not find vendored argparse at ${ARGPARSE_SUBMODULE_DIR}. "
            "Initialize submodules with: git submodule update --init --recursive"
        )
    endif()

    add_subdirectory(external/argparse)

    add_executable(bubblegun_cpp src/main.cpp)

    target_compile_options(bubblegun_cpp
        PRIVATE
            -O3
            -Wall
            -Wextra
            -Wpedantic
    )

    target_link_libraries(bubblegun_cpp
        PRIVATE
            bubblegun
            argparse::argparse
    )
endif()

if(BUBBLEGUN_BUILD_TESTS)
    enable_testing()
    add_executable(test_bubbles tests/test_bubbles.cpp)
    target_link_libraries(test_bubbles PRIVATE bubblegun)
    # Independent seed ranges, so that ctest -j runs them side by side.
    foreach(part RANGE 0 3)
        math(EXPR first_seed "${part} * 20000")
        add_test(NAME bubbles_${part} COMMAND test_bubbles ${first_seed} 20000)
    endforeach()
    if(BUBBLEGUN_WITH_GFA_READER)
        add_executable(test_loading tests/test_loading.cpp)
        target_link_libraries(test_loading PRIVATE bubblegun)
        foreach(part RANGE 0 3)
            math(EXPR first_seed "${part} * 1000")
            add_test(NAME loading_${part} COMMAND test_loading ${first_seed} 1000)
        endforeach()
        add_executable(test_bubble_index tests/test_bubble_index.cpp)
        target_link_libraries(test_bubble_index PRIVATE bubblegun)
        add_test(NAME bubble_index COMMAND test_bubble_index)
    endif()
    if(BUBBLEGUN_WITH_GFAIDX AND BUBBLEGUN_BUILD_CLI)
        find_package(Python3 COMPONENTS Interpreter REQUIRED)
        add_test(NAME extract
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_extract.py
                    $<TARGET_FILE:bubblegun_cpp> $<TARGET_FILE:gfaidx::gfaidx_cli>)
    endif()
endif()
