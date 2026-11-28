include_guard(GLOBAL)

# The RTL every FPGA host builds beside the machine's: RP6502_FPGA_RTL is
# what a host's project lists, from RP6502_FPGA_CORE.
set(RP6502_FPGA_CORE ${CMAKE_CURRENT_LIST_DIR}/core)
set(RP6502_FPGA_RTL
    ${RP6502_FPGA_CORE}/fpga_sdram.sv
    ${RP6502_FPGA_CORE}/fpga_stage.sv)
