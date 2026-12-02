rp6502_add_machine_test(xregs FIRMWARE MACHINE pocket JOBS 1
    SOURCES test_xregs.cpp
    INCLUDES ${RP6502_TESTS_DIR}/cpu/ria
    DEFS XREG_ROM="${XREG_ROM}"
    DEPENDS xreg_roms
    TIMEOUT 900)

rp6502_add_module_test(rxregs MACHINE mister
    TOP regs
    RTL ${RP6502_SRC}/core/ria/regs.sv
    ARGS -Wno-VARHIDDEN
    TIMEOUT 120)

rp6502_add_module_test(irqregs MACHINE mister
    TOP regs
    RTL ${RP6502_SRC}/core/ria/regs.sv
    ARGS -Wno-VARHIDDEN
    TIMEOUT 120)

rp6502_add_module_test(opregs MACHINE mister
    TOP regs
    RTL ${RP6502_SRC}/core/ria/regs.sv
    ARGS -Wno-VARHIDDEN
    TIMEOUT 120)
