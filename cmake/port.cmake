# BISR: CMake targets for the recompiled-game runtime in port/.
#
# The real game build needs the user's own ROM and is driven by
# port/recomp/setup_game.py (Windows) as before. These targets build what can
# be built WITHOUT a ROM, so CI can check the runtime on every platform:
#   - unit tests of the runtime (scheduler, ARM7 touch/mic, input mapping)
#   - a link check of the complete runtime against ROM-free stubs
#     (port/recomp/test/romfree), headless and - if SDL3 is found - with the
#     SDL frontend. Those programs cannot run the game.

set(BISR_PORT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/port/recomp)
set(BISR_RT ${BISR_PORT_DIR}/runtime)

option(BISR_PORT_LINK_CHECK "Link the complete runtime against ROM-free stubs (GCC/Clang)" ON)
option(BISR_WITH_SDL "Also link the SDL3 frontend if SDL3 is available" ON)

function(bisr_port_c_options target)
    set_target_properties(${target} PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)
    if(NOT MSVC)
        # BISR: calling an undeclared function is an error on newer compilers (GCC 14, Clang);
        # make it one everywhere, also under -w, so a missing #include fails locally too
        target_compile_options(${target} PRIVATE -Werror=implicit-function-declaration)
    endif()
    target_include_directories(${target} PRIVATE ${BISR_PORT_DIR}/include ${BISR_RT})
    if(NOT MSVC)
        target_link_libraries(${target} PRIVATE m)
    endif()
endfunction()

# ---- Unit tests (no ROM, no SDL)
add_executable(bis_test_sched ${BISR_PORT_DIR}/test/test_sched.c ${BISR_RT}/sched.c)
bisr_port_c_options(bis_test_sched)
add_test(NAME port_sched COMMAND bis_test_sched)

add_executable(bis_test_arm7_spi ${BISR_PORT_DIR}/test/test_arm7_spi.c ${BISR_RT}/arm7_spi.c)
bisr_port_c_options(bis_test_arm7_spi)
add_test(NAME port_arm7_spi COMMAND bis_test_arm7_spi)

add_executable(bis_test_input_map ${BISR_PORT_DIR}/test/test_input_map.c ${BISR_RT}/input_map.c)
bisr_port_c_options(bis_test_input_map)
add_test(NAME port_input_map COMMAND bis_test_input_map)

# ---- ROM-free link checks of the complete runtime (GNU C, as upstream)
if(BISR_PORT_LINK_CHECK AND NOT MSVC)
    set(BISR_RT_SOURCES
        ${BISR_RT}/boot_test.c ${BISR_RT}/sched.c ${BISR_RT}/threads_hle.c ${BISR_RT}/arm7_hle.c
        ${BISR_RT}/card.c ${BISR_RT}/vram.c ${BISR_RT}/render2d.c ${BISR_RT}/gpu3d.c ${BISR_RT}/smc.c
        ${BISR_RT}/png.c ${BISR_RT}/hostprof.c ${BISR_RT}/sound.c ${BISR_RT}/arm7_spi.c ${BISR_RT}/input_map.c ${BISR_RT}/bisr_io.c ${BISR_RT}/restart.c ${BISR_RT}/text_speed.c
        ${BISR_PORT_DIR}/test/romfree/stubs.c)

    add_executable(bis_runtime_romfree ${BISR_RT_SOURCES})
    bisr_port_c_options(bis_runtime_romfree)
    target_include_directories(bis_runtime_romfree PRIVATE ${BISR_PORT_DIR}/test/romfree)
    target_compile_definitions(bis_runtime_romfree PRIVATE RC_TRACE)
    # BISR: no -w here: the runtime builds without default warnings, and -w would also hide
    # -Werror=implicit-function-declaration (a missing #include broke CI for 0.2.4)
    if(WIN32)
        target_link_libraries(bis_runtime_romfree PRIVATE winmm)
    endif()

    if(BISR_WITH_SDL)
        find_package(SDL3 CONFIG QUIET)
        if(SDL3_FOUND)
            message(STATUS "BISR: SDL3 ${SDL3_VERSION} found - linking the SDL frontend (ROM-free)")
            add_executable(bis_pc_romfree ${BISR_RT_SOURCES} ${BISR_RT}/frontend_sdl.c)
            bisr_port_c_options(bis_pc_romfree)
            target_include_directories(bis_pc_romfree PRIVATE ${BISR_PORT_DIR}/test/romfree)
            target_compile_definitions(bis_pc_romfree PRIVATE RC_TRACE PLATFORM_SDL)
            target_link_libraries(bis_pc_romfree PRIVATE SDL3::SDL3)
            if(WIN32)
                target_link_libraries(bis_pc_romfree PRIVATE winmm)
            endif()
            # BISR: frontend integration test (offscreen video, virtual gamepad, no ROM)
            add_executable(bis_test_frontend_sdl ${BISR_PORT_DIR}/test/test_frontend_sdl.c
                           ${BISR_RT}/frontend_sdl.c ${BISR_RT}/input_map.c)
            bisr_port_c_options(bis_test_frontend_sdl)
            target_compile_definitions(bis_test_frontend_sdl PRIVATE PLATFORM_SDL)
            target_link_libraries(bis_test_frontend_sdl PRIVATE SDL3::SDL3)
            file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/frontend_shots)
            add_test(NAME port_frontend_sdl COMMAND bis_test_frontend_sdl ${CMAKE_CURRENT_BINARY_DIR}/frontend_shots)
        else()
            message(STATUS "BISR: SDL3 not found - skipping the SDL frontend link check")
        endif()
    endif()
endif()

# ---- Save-file round trip through the ARM7 card replacement (no ROM)
add_executable(bis_test_save ${BISR_PORT_DIR}/test/test_save.c ${BISR_RT}/arm7_hle.c ${BISR_RT}/arm7_spi.c
               ${BISR_RT}/bisr_io.c)
bisr_port_c_options(bis_test_save)
add_test(NAME port_save COMMAND bis_test_save ${CMAKE_CURRENT_BINARY_DIR})

# ---- BISR: ARM7 sound driver with synthetic sequences (pitch, LFO, portamento, queue)
add_executable(bis_test_sound ${BISR_PORT_DIR}/test/test_sound.c ${BISR_RT}/sound.c)
bisr_port_c_options(bis_test_sound)
add_test(NAME port_sound COMMAND bis_test_sound)

# ---- BISR 0.2.7: sound driver with random synthetic input (robustness; see the file header)
add_executable(bis_test_sound_fuzz ${BISR_PORT_DIR}/test/test_sound_fuzz.c ${BISR_RT}/sound.c)
bisr_port_c_options(bis_test_sound_fuzz)
add_test(NAME port_sound_fuzz COMMAND bis_test_sound_fuzz 200)

# ---- BISR: text speed flag logic (clMesWin::advanceText hook)
add_executable(bis_test_text_speed ${BISR_PORT_DIR}/test/test_text_speed.c ${BISR_RT}/text_speed.c)
bisr_port_c_options(bis_test_text_speed)
add_test(NAME port_text_speed COMMAND bis_test_text_speed)

# ---- Soft-reset restart keeps the original arguments (spaces, quotes)
add_executable(bis_test_restart ${BISR_PORT_DIR}/test/test_restart.c ${BISR_RT}/restart.c)
bisr_port_c_options(bis_test_restart)
add_test(NAME port_restart COMMAND bis_test_restart)

# ---- BISR: ROM check for alternate dumps (rom_check.py, setup_game.verify_modules)
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  add_test(NAME port_rom_check COMMAND ${Python3_EXECUTABLE} -I ${BISR_PORT_DIR}/test/test_rom_check.py)
endif()
