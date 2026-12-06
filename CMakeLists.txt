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
option(BISR_SANITIZE "Build everything with AddressSanitizer and UndefinedBehaviorSanitizer (GCC/Clang)" OFF)
if(BISR_SANITIZE AND NOT MSVC)
    # BISR 0.2.7: CI job "Linux sanitizers" runs all tests like this; any report fails the test
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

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
    src/rom/supported.cpp
    src/rom/profiles.cpp)
target_include_directories(bisr_rom PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
bisr_set_warnings(bisr_rom)

# --- Launcher logic (no UI; unit-tested everywhere) and the Windows launcher BISR.exe ---
add_library(bisr_launcher_core src/launcher/core.cpp)
target_link_libraries(bisr_launcher_core PUBLIC bisr_rom)
bisr_set_warnings(bisr_launcher_core)
# BISR 0.3.2: the commit goes into diagnostic reports (configure time; "unknown" without git)
set(BISR_GIT_COMMIT "unknown")
find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse --short=12 HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                    OUTPUT_VARIABLE BISR_GIT_OUT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE BISR_GIT_RES)
    if(BISR_GIT_RES EQUAL 0 AND BISR_GIT_OUT MATCHES "^[0-9a-f]+$")
        set(BISR_GIT_COMMIT ${BISR_GIT_OUT})
    endif()
endif()
target_compile_definitions(bisr_launcher_core PRIVATE BISR_GIT_COMMIT="${BISR_GIT_COMMIT}")

if(WIN32)
    add_executable(BISR WIN32 src/launcher/win32_main.cpp src/launcher/bisr.rc)
    target_link_libraries(BISR PRIVATE bisr_launcher_core comctl32 comdlg32 shell32 ole32 uuid urlmon)
    target_compile_definitions(BISR PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    if(MINGW)
        # No build time in the PE header, so the same compiler and sources give the same EXE.
        target_link_options(BISR PRIVATE -municode -static -Wl,--no-insert-timestamp)
    elseif(MSVC)
        target_link_options(BISR PRIVATE /MANIFEST:NO /Brepro)   # bisr.rc embeds bisr.manifest
    endif()
    bisr_set_warnings(BISR)
endif()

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
