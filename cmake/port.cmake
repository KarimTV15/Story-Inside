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
    # BISR 0.3.2: diag.c uses a mutex and a watchdog thread
    if(NOT WIN32)
        target_link_libraries(${target} PRIVATE Threads::Threads)
    endif()
endfunction()
if(NOT WIN32)
    set(THREADS_PREFER_PTHREAD_FLAG ON)
    find_package(Threads REQUIRED)
endif()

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

find_package(Python3 COMPONENTS Interpreter QUIET)   # BISR 0.3.2: also for port_whole_app_logs

# ---- ROM-free link checks of the complete runtime (GNU C, as upstream)
if(BISR_PORT_LINK_CHECK AND NOT MSVC)
    set(BISR_RT_SOURCES
        ${BISR_RT}/boot_test.c ${BISR_RT}/sched.c ${BISR_RT}/threads_hle.c ${BISR_RT}/arm7_hle.c
        ${BISR_RT}/card.c ${BISR_RT}/vram.c ${BISR_RT}/render2d.c ${BISR_RT}/gpu3d.c ${BISR_RT}/smc.c
        ${BISR_RT}/png.c ${BISR_RT}/hostprof.c ${BISR_RT}/sound.c ${BISR_RT}/arm7_spi.c ${BISR_RT}/input_map.c ${BISR_RT}/bisr_io.c ${BISR_RT}/restart.c ${BISR_RT}/text_speed.c ${BISR_RT}/save_trace.c ${BISR_RT}/game_guards.c
        ${BISR_RT}/diag.c ${BISR_RT}/battle_trace.c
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
            # BISR 0.2.7: ROM-free whole-application test: the complete windowed runtime with a
            # synthetic rc_main instead of the game (port/recomp/test/romfree/harness_main.c)
            set(BISR_HARNESS_SOURCES ${BISR_RT_SOURCES})
            list(REMOVE_ITEM BISR_HARNESS_SOURCES ${BISR_PORT_DIR}/test/romfree/stubs.c)
            add_executable(bis_pc_harness ${BISR_HARNESS_SOURCES} ${BISR_RT}/frontend_sdl.c
                           ${BISR_PORT_DIR}/test/romfree/harness_main.c)
            bisr_port_c_options(bis_pc_harness)
            target_include_directories(bis_pc_harness PRIVATE ${BISR_PORT_DIR}/test/romfree)
            target_compile_definitions(bis_pc_harness PRIVATE PLATFORM_SDL)
            target_link_libraries(bis_pc_harness PRIVATE SDL3::SDL3)
            if(WIN32)
                target_link_libraries(bis_pc_harness PRIVATE winmm)
            endif()
            # synthetic stand-ins for the extracted game files and the ROM (no game data)
            set(BISR_HARNESS_DIR ${CMAKE_CURRENT_BINARY_DIR}/harness)
            foreach(f arm9.bin itcm.bin dtcm.bin)
                file(WRITE ${BISR_HARNESS_DIR}/extract/eur/arm9/${f} "")
            endforeach()
            string(REPEAT "BISR synthetic test file, not a ROM. " 64 BISR_HARNESS_ROM)
            file(WRITE ${BISR_HARNESS_DIR}/synthetic.nds "${BISR_HARNESS_ROM}")
            if(APPLE)
                set(BISR_HARNESS_VIDEO dummy)
            else()
                set(BISR_HARNESS_VIDEO offscreen)
            endif()
            add_test(NAME port_whole_app
                     COMMAND bis_pc_harness ${BISR_HARNESS_DIR}/extract/eur --rom ${BISR_HARNESS_DIR}/synthetic.nds
                             --save ${BISR_HARNESS_DIR}/bis.sav 5000)
            set_tests_properties(port_whole_app PROPERTIES
                ENVIRONMENT "SDL_VIDEO_DRIVER=${BISR_HARNESS_VIDEO};SDL_RENDER_DRIVER=software;SDL_AUDIO_DRIVER=dummy;BIS_SCALE=2;BIS_NO_RESTART=1;BISR_HARNESS_SHOT=${BISR_HARNESS_DIR}/shot.bmp;BIS_LOG_DIR=${BISR_HARNESS_DIR}/logs;BIS_LOG_LEVEL=detailed"
                PASS_REGULAR_EXPRESSION "HARNESS OK.*BISR: normal exit"
                FAIL_REGULAR_EXPRESSION "HARNESS FAIL"
                FIXTURES_SETUP bisr_harness_logs
                TIMEOUT 300)
            # BISR 0.3.2: the diagnostic files of that run (headers, footers, summary, no home path)
            if(Python3_Interpreter_FOUND)
                add_test(NAME port_whole_app_logs
                         COMMAND ${Python3_EXECUTABLE} -I ${BISR_PORT_DIR}/test/check_diag_logs.py ${BISR_HARNESS_DIR}/logs)
                set_tests_properties(port_whole_app_logs PROPERTIES FIXTURES_REQUIRED bisr_harness_logs)
            endif()
            # the same in the default layout of new installs (immersive 16:9), started in fullscreen
            add_test(NAME port_whole_app_immersive
                     COMMAND bis_pc_harness ${BISR_HARNESS_DIR}/extract/eur --rom ${BISR_HARNESS_DIR}/synthetic.nds
                             --save ${BISR_HARNESS_DIR}/bis.sav 5000)
            set_tests_properties(port_whole_app_immersive PROPERTIES
                ENVIRONMENT "SDL_VIDEO_DRIVER=${BISR_HARNESS_VIDEO};SDL_RENDER_DRIVER=software;SDL_AUDIO_DRIVER=dummy;BIS_LAYOUT=immersive;BIS_OVERLAY=auto;BIS_FULLSCREEN=1;BIS_NO_RESTART=1;BIS_LOG_DIR=${BISR_HARNESS_DIR}/logs_immersive"
                PASS_REGULAR_EXPRESSION "HARNESS OK.*BISR: normal exit"
                FAIL_REGULAR_EXPRESSION "HARNESS FAIL"
                TIMEOUT 300)

            # BISR: frontend integration test (offscreen video, virtual gamepad, no ROM)
            add_executable(bis_test_frontend_sdl ${BISR_PORT_DIR}/test/test_frontend_sdl.c
                           ${BISR_RT}/frontend_sdl.c ${BISR_RT}/input_map.c ${BISR_RT}/diag.c ${BISR_RT}/bisr_io.c)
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
               ${BISR_RT}/bisr_io.c ${BISR_RT}/diag.c)
bisr_port_c_options(bis_test_save)
add_test(NAME port_save COMMAND bis_test_save ${CMAKE_CURRENT_BINARY_DIR})

# ---- BISR 0.3.4: VCount/VBlank decision while all threads wait (Save Album -> save screen hang)
add_executable(bis_test_scanline ${BISR_PORT_DIR}/test/test_scanline.c)
bisr_port_c_options(bis_test_scanline)
target_include_directories(bis_test_scanline PRIVATE ${BISR_RT})
add_test(NAME port_scanline COMMAND bis_test_scanline)

# ---- BISR 0.2.10: trace of the game's save calls + summary verdict, through the real card code
add_executable(bis_test_save_trace ${BISR_PORT_DIR}/test/test_save_trace.c ${BISR_RT}/save_trace.c
               ${BISR_RT}/arm7_hle.c ${BISR_RT}/arm7_spi.c ${BISR_RT}/bisr_io.c ${BISR_RT}/diag.c)
bisr_port_c_options(bis_test_save_trace)
target_include_directories(bis_test_save_trace PRIVATE ${BISR_PORT_DIR}/test/romfree)
add_test(NAME port_save_trace COMMAND bis_test_save_trace ${CMAKE_CURRENT_BINARY_DIR})

# BISR 0.3.1: guard against impossible texture-transfer entries (battle crash)
add_executable(bis_test_game_guards ${BISR_PORT_DIR}/test/test_game_guards.c ${BISR_RT}/game_guards.c
               ${BISR_RT}/diag.c ${BISR_RT}/bisr_io.c)
bisr_port_c_options(bis_test_game_guards)
target_include_directories(bis_test_game_guards PRIVATE ${BISR_PORT_DIR}/test/romfree ${BISR_RT})
add_test(NAME port_game_guards COMMAND bis_test_game_guards)

# ---- BISR 0.3.2: structured diagnostics (events, IDs, rotation, limits, crash report, summary)
add_executable(bis_test_diag ${BISR_PORT_DIR}/test/test_diag.c ${BISR_RT}/diag.c ${BISR_RT}/bisr_io.c)
bisr_port_c_options(bis_test_diag)
add_test(NAME port_diag COMMAND bis_test_diag ${CMAKE_CURRENT_BINARY_DIR})

# ---- BISR: ARM7 sound driver with synthetic sequences (pitch, LFO, portamento, queue)
add_executable(bis_test_sound ${BISR_PORT_DIR}/test/test_sound.c ${BISR_RT}/sound.c ${BISR_RT}/diag.c ${BISR_RT}/bisr_io.c)
bisr_port_c_options(bis_test_sound)
add_test(NAME port_sound COMMAND bis_test_sound)

# ---- BISR 0.2.7: sound driver with random synthetic input (robustness; see the file header)
add_executable(bis_test_sound_fuzz ${BISR_PORT_DIR}/test/test_sound_fuzz.c ${BISR_RT}/sound.c ${BISR_RT}/diag.c ${BISR_RT}/bisr_io.c)
bisr_port_c_options(bis_test_sound_fuzz)
add_test(NAME port_sound_fuzz COMMAND bis_test_sound_fuzz 200)

# ---- BISR: text speed flag logic (clMesWin::advanceText hook)
# ---- BISR 0.2.9: 2D renderer with synthetic VRAM/OAM (sprites, affine, windows, mosaic, BGs)
add_executable(bis_test_crash ${BISR_PORT_DIR}/test/test_crash.c ${BISR_RT}/bisr_io.c)
bisr_port_c_options(bis_test_crash)
add_test(NAME port_crash_report COMMAND bis_test_crash)
add_executable(bis_test_render2d ${BISR_PORT_DIR}/test/test_render2d.c ${BISR_RT}/render2d.c ${BISR_RT}/vram.c)
bisr_port_c_options(bis_test_render2d)
add_test(NAME port_render2d COMMAND bis_test_render2d)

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
  add_test(NAME port_region_config COMMAND ${Python3_EXECUTABLE} -I ${BISR_PORT_DIR}/test/test_region_config.py)
  add_test(NAME port_recomp_entries COMMAND ${Python3_EXECUTABLE} -I ${BISR_PORT_DIR}/test/test_recomp_entries.py)
  add_test(NAME port_recomp_semantics COMMAND ${Python3_EXECUTABLE} -I ${BISR_PORT_DIR}/test/test_recomp_semantics.py)
endif()
