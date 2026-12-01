if(RP6502_TEST_TREE STREQUAL "rtl")
    if(RP6502_SOFT_CPU)
        rp6502_add_machine_test(rw FIRMWARE MUT MACHINE mister
            SOURCES test_rw.cpp
            TIMEOUT 900)
    endif()
elseif(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(rw LIBS mut_emu
        SOURCES test_rw.cpp
        TIMEOUT 60)
endif()

if(RP6502_TEST_TREE STREQUAL "rtl")
    if(RP6502_SOFT_CPU)
        rp6502_add_machine_test(xram FIRMWARE MUT MACHINE pocket
            SOURCES test_xram.cpp
            TIMEOUT 900)
    endif()
elseif(RP6502_TEST_TREE STREQUAL "libretro")
    rp6502_add_test(xram LIBS mut_libretro
        SOURCES test_xram.cpp
        TIMEOUT 120)
elseif(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(xram LIBS mut_emu
        SOURCES test_xram.cpp
        TIMEOUT 60)
endif()
