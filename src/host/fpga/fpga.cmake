include_guard(GLOBAL)

# The RTL of RP6502_FPGA_CORE, the memory path of a host whose memory is
# an SDRAM, fpga_stage in front of fpga_sdram: RP6502_FPGA_RTL is what
# such a host's project lists beside the machine's.
set(RP6502_FPGA_CORE ${CMAKE_CURRENT_LIST_DIR}/core)
set(RP6502_FPGA_RTL
    ${RP6502_FPGA_CORE}/fpga_sdram.sv
    ${RP6502_FPGA_CORE}/fpga_stage.sv)
