# fpga_sdram and the chip model in the Pocket's geometry, its 64 MB
# mobile part, which sleeps.
rp6502_add_module_test(fsdram_pocket
    SOURCES test_fsdram.cpp
    TOP tb_fsdram
    PREFIX Vtb_fsdram_pocket
    RTL ${RP6502_FPGA_CORE}/fpga_sdram.sv
        ${RP6502_FPGA_TB}/sdram_model.sv ${RP6502_FPGA_TB}/tb_fsdram.sv
    ARGS -GCOL_W=10
    DEFS FSDRAM_COL_W=10
    TIMEOUT 300)

# The soft CPU's memory map every FPGA host shares, against the linker
# script, the cache's package and the staging store.
add_test(NAME mem_map
    COMMAND ${RP6502_PYTHON}
        ${RP6502_SRC}/host/fpga/gen/mem_map_gate.py
        --mmio ${RP6502_SRC}/host/fpga/sw/mmio.h
        --mem ${RP6502_SRC}/core/riscv/mem_pkg.sv
        --link ${RP6502_SRC}/host/fpga/sw/link.ld
        --stage ${RP6502_FPGA_CORE}/fpga_stage.sv)
set_tests_properties(mem_map PROPERTIES LABELS "gate;host.fpga")
