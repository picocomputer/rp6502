# The soft CPU's memory map every FPGA host shares, against the linker
# script and the cache's package. The Pocket job runs it.
rp6502_test_machine(pocket _pocket)
if(_pocket)
    add_test(NAME mem_map
        COMMAND ${RP6502_PYTHON}
            ${RP6502_SRC}/host/fpga/gen/mem_map_gate.py
            --mmio ${RP6502_SRC}/host/fpga/sw/mmio.h
            --mem ${RP6502_SRC}/core/riscv/mem_pkg.sv
            --link ${RP6502_SRC}/host/fpga/sw/link.ld)
    set_tests_properties(mem_map PROPERTIES LABELS "gate;host.fpga;pocket")
endif()
