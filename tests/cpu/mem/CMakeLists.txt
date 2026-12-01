if(RP6502_TEST_TREE STREQUAL "rtl")
    if(RP6502_SOFT_CPU)
        rp6502_add_machine_test(rw FIRMWARE
            SOURCES test_rw.cpp ${RP6502_BENCH}/mut_rtl.cpp
            TIMEOUT 900)
    endif()
elseif(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(rw LIBS emu_core
        SOURCES test_rw.cpp ${RP6502_BENCH}/mut_emu.c
        INCLUDES ${RP6502_BENCH}
        TIMEOUT 60)
endif()

if(RP6502_TEST_TREE STREQUAL "rtl")
    if(RP6502_SOFT_CPU)
        rp6502_add_machine_test(xram FIRMWARE
            SOURCES test_xram.cpp ${RP6502_BENCH}/mut_rtl.cpp
            TIMEOUT 900)
    endif()
elseif(RP6502_TEST_TREE STREQUAL "libretro")
    rp6502_add_test(xram LIBS ${CMAKE_DL_LIBS}
        SOURCES test_xram.cpp ${RP6502_BENCH}/mut_libretro.c
        INCLUDES ${RP6502_BENCH} ${RP6502_LIBRETRO_INCLUDE}
        DEFS RETRO_SO="$<TARGET_FILE:rp6502_libretro>"
        DEPENDS rp6502_libretro
        TIMEOUT 120)
elseif(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(xram LIBS emu_core
        SOURCES test_xram.cpp ${RP6502_BENCH}/mut_emu.c
        INCLUDES ${RP6502_BENCH}
        TIMEOUT 60)
endif()
