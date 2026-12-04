add_executable(bisr_tests
    test_main.cpp
    test_crc16.cpp
    test_nds_header.cpp
    test_hash.cpp
    test_supported.cpp
    test_profiles.cpp
    test_launcher_core.cpp)
target_link_libraries(bisr_tests PRIVATE bisr_rom bisr_launcher_core)
target_compile_definitions(bisr_tests PRIVATE BISR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")   # BISR 0.2.6: tests read pinned files
bisr_set_warnings(bisr_tests)

# Unit tests use synthetic fixtures only. They never need a ROM.
add_test(NAME bisr_unit_tests COMMAND bisr_tests)
