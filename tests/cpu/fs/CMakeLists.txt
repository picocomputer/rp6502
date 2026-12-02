# The host's own drive, FS: or the Windows letters, which a game player
# such as the libretro core does not give its program.
if(NOT TARGET rp6502_libretro)
    rp6502_add_test(fs SOURCES test_fs.c ${RP6502_TB_HOSTOS} LIBS emu_core)
endif()

# SAVE:, the FatFs volume in a ROM's .sav, on every machine that has it.
rp6502_add_test(save SOURCES test_save.c ${RP6502_TB_HOSTOS}
    LIBS emu_core ROM ${ADVENTURE_ROM})

# core/api/std.c and core/api/dir.c built with rows/drivers.h, a table of two
# drives made up in test_rows.c, and dir.c routing between them.
rp6502_add_test(rows
    SOURCES test_rows.c ${RP6502_SRC}/core/api/std.c ${RP6502_SRC}/core/api/dir.c
    INCLUDES ${CMAKE_CURRENT_LIST_DIR}/rows
    LIBS emu_core)

if(NOT TARGET rp6502_libretro)
    rp6502_add_test(drive SOURCES test_drive.c ${RP6502_TB_HOSTOS}
        LIBS emu_core ROM ${ADVENTURE_ROM})
endif()

if(TARGET rp6502-emu)
    rp6502_add_script_test(NAME dir COMMAND dir.py)
    rp6502_add_script_test(NAME drive COMMAND drive.py)
    rp6502_add_script_test(NAME execrel COMMAND execrel.py)
    rp6502_add_script_test(NAME file COMMAND file.py)
    rp6502_add_script_test(NAME savedrive COMMAND savedrive.py NO_SAVE_FILE)
    rp6502_add_script_test(NAME savecp COMMAND savedrive.py)
    rp6502_add_script_test(NAME savetwo COMMAND savedrive.py)
    rp6502_add_script_test(NAME stream COMMAND stream.py)
endif()
