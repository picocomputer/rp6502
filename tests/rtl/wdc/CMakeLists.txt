set(CPU_WDC ${RP6502_TESTS_DIR}/cpu/wdc)

rp6502_add_module_test(phi2 MACHINE mister
    TOP phi2
    RTL ${RP6502_SRC}/core/wdc/phi2.sv
    TIMEOUT 120)

rp6502_add_module_test(lockstep MACHINE mister
    TOP cpu
    RTL ${RP6502_ASSETS}/cpu_rom_pkg.sv ${RP6502_SRC}/core/wdc/cpu.sv
    SOURCES test_lockstep.cpp ${CPU_WDC}/rtl_dut.cpp
        ${CPU_WDC}/chips_dut.c lockstep.c ${CPU_WDC}/lockstep_scen.c
    INCLUDES ${CPU_WDC} ${CMAKE_CURRENT_LIST_DIR} ${RP6502_VENDOR}
    DEPENDS rp6502_gen_assets
    TIMEOUT 300)

rp6502_add_module_test(freeze MACHINE mister
    TOP cpu
    RTL ${RP6502_ASSETS}/cpu_rom_pkg.sv ${RP6502_SRC}/core/wdc/cpu.sv
    DEPENDS rp6502_gen_assets
    TIMEOUT 300)

# wiring.sdc's four-clock multicycle into the 6502, checked on every clock
# while the soft CPU changes what the 6502 reads (tb_multicycle.h).
rp6502_add_machine_test(multicycle SHARDS 1 TIMEOUT 600 MACHINE pocket)
