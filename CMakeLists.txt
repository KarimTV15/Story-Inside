cmake_minimum_required(VERSION 3.20)

project(BISR
    VERSION 0.0.1
    DESCRIPTION "Mario & Luigi: Bowser's Inside Story Recompiled"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(BISR_BUILD_TESTS "Build BISR unit tests" ON)
option(BISR_BUILD_TOOLS "Build BISR command-line tools" ON)
option(BISR_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

function(bisr_set_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive-)
        if(BISR_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
        if(BISR_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

# --- Core ROM-format library (no game data, format parsing only) ---
add_library(bisr_rom
    src/rom/crc16.cpp
    src/rom/nds_header.cpp
    src/rom/hash.cpp
    src/rom/supported.cpp)
target_include_directories(bisr_rom PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
bisr_set_warnings(bisr_rom)

if(BISR_BUILD_TOOLS)
    add_executable(bisr-rominfo tools/bisr-rominfo/main.cpp)
    target_link_libraries(bisr-rominfo PRIVATE bisr_rom)
    bisr_set_warnings(bisr-rominfo)
endif()

if(BISR_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

option(BISR_BUILD_PORT "Build the port/ runtime tests and ROM-free link checks" ON)
if(BISR_BUILD_PORT)
    if(NOT BISR_BUILD_TESTS)
        enable_testing()
    endif()
    include(cmake/port.cmake)
endif()
