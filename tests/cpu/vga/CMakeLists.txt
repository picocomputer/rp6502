if(RP6502_TEST_TREE STREQUAL "rtl")
    rp6502_add_machine_test(modes FIRMWARE MUT SHARDS 12 MACHINE both
        SOURCES test_modes.c
        DEFS ROMS_DIR="${RP6502_TEST_CORPUS}"
        DEPENDS rp6502_test_corpus
        TIMEOUT 1800)
elseif(RP6502_TEST_TREE STREQUAL "libretro")
    rp6502_add_test(modes LIBS mut_libretro SHARDS 1
        SOURCES test_modes.c
        DEFS ROMS_DIR="${RP6502_TEST_CORPUS}"
        DEPENDS rp6502_test_corpus
        TIMEOUT 300)
elseif(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(modes LIBS mut_emu SHARDS 2
        SOURCES test_modes.c
        DEFS ROMS_DIR="${RP6502_TEST_CORPUS}"
        DEPENDS rp6502_test_corpus
        TIMEOUT 300)
endif()

if(RP6502_TEST_TREE STREQUAL "rtl")
    if(RP6502_SOFT_CPU)
        rp6502_add_machine_test(banner FIRMWARE MUT MACHINE pocket
            SOURCES test_banner.cpp
            TIMEOUT 900)
    endif()
elseif(RP6502_TEST_TREE STREQUAL "libretro")
    rp6502_add_test(banner LIBS mut_libretro
        SOURCES test_banner.cpp
        TIMEOUT 120)
elseif(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(banner LIBS mut_emu
        SOURCES test_banner.cpp
        TIMEOUT 60)
endif()

if(RP6502_TEST_TREE STREQUAL "rtl")
    if(RP6502_SOFT_CPU)
        rp6502_add_machine_test(session FIRMWARE MUT MACHINE pocket
            SOURCES test_session.cpp
            TIMEOUT 900)
    endif()
elseif(RP6502_TEST_TREE STREQUAL "libretro")
    rp6502_add_test(session LIBS mut_libretro
        SOURCES test_session.cpp
        TIMEOUT 120)
elseif(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(session LIBS mut_emu
        SOURCES test_session.cpp
        TIMEOUT 60)
endif()

if(RP6502_TEST_TREE STREQUAL "rtl")
    if(RP6502_SOFT_CPU)
        rp6502_add_machine_test(compare FIRMWARE MUT MACHINE mister
            SOURCES test_compare.cpp
            TIMEOUT 900)
    endif()
elseif(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(compare LIBS mut_emu
        SOURCES test_compare.cpp
        TIMEOUT 60)
endif()

if(RP6502_TEST_TREE STREQUAL "sokol")
    add_test(NAME vidmodes_corpus
        COMMAND ${RP6502_PYTHON}
            ${CMAKE_CURRENT_LIST_DIR}/vidmodes_gate.py
            --manifest ${RP6502_TEST_CORPUS}/manifest.txt
            --suite ${CMAKE_CURRENT_LIST_DIR}/test_modes.c
            --suite ${RP6502_TESTS_DIR}/rtl/vga/test_vidregs.cpp)
    set_tests_properties(vidmodes_corpus PROPERTIES LABELS "gate;cpu.vga")
endif()

if(RP6502_TEST_TREE STREQUAL "rtl")
    if(RP6502_SOFT_CPU)
        rp6502_add_machine_test(vsync FIRMWARE MUT MACHINE pocket
            SOURCES test_vsync.cpp
            DEFS VSYNC_ROM="${VSYNC_ROM}"
            DEPENDS vsync_roms
            TIMEOUT 900)
    endif()
elseif(RP6502_TEST_TREE STREQUAL "libretro")
    rp6502_add_test(vsync LIBS mut_libretro
        SOURCES test_vsync.cpp
        DEFS VSYNC_ROM="${VSYNC_ROM}"
        DEPENDS vsync_roms
        TIMEOUT 120)
elseif(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(vsync LIBS mut_emu
        SOURCES test_vsync.cpp
        DEFS VSYNC_ROM="${VSYNC_ROM}"
        DEPENDS vsync_roms
        TIMEOUT 60)
endif()

if(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(progmap LIBS emu_core_test SOURCES test_progmap.c TIMEOUT 60)
endif()
