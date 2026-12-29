# The assembler's own tests. Some run what it made in the emulator.
add_test(NAME rp6asm
    COMMAND ${CMAKE_COMMAND} -E env RP6502_EMU=$<TARGET_FILE:rp6502-emu>
        ${RP6502_PYTHON} ${CMAKE_CURRENT_LIST_DIR}/test_rp6asm.py)
