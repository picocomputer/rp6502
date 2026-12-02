# filetest.rp6502 (filetest.py) on each machine a build tree has; run.py
# judges what it prints by expect.py. README.md has the rest.

if(TARGET rp6502-emu)
    # SAVE:, the .sav that each test is given, and the host's own drive in
    # the test's folder.
    rp6502_add_script_test(NAME filetest_save COMMAND filetest.py)
    rp6502_add_script_test(NAME filetest_fs COMMAND filetest.py)
endif()

if(TARGET rp6502_libretro)
    # The core keeps the ROM's lines in xram, which the test writes to
    # filetest.log for the judge.
    rp6502_add_test(filetest
        SOURCES ${RP6502_TESTS_DIR}/host/libretro/test_filetest.c
        LIBS ${CMAKE_DL_LIBS}
        INCLUDES ${RP6502_BENCH} ${RP6502_LIBRETRO_INCLUDE}
        DEFS RETRO_SO="$<TARGET_FILE:rp6502_libretro>"
            FILETEST_ROM="${FILETEST_ROM}"
        DEPENDS rp6502_libretro filetest_roms
        TIMEOUT 120)
    add_test(NAME filetest.libretro
        COMMAND ${RP6502_PYTHON} ${CMAKE_CURRENT_LIST_DIR}/run.py
            judge --machine libretro ${CMAKE_CURRENT_BINARY_DIR}/filetest.log)
    set_tests_properties(filetest PROPERTIES FIXTURES_SETUP filetest_libretro_log)
    set_tests_properties(filetest.libretro PROPERTIES
        FIXTURES_REQUIRED filetest_libretro_log
        TIMEOUT 60
        LABELS "script;filetest")
endif()
