# fpga_sdram and the chip model in each host's geometry: the Pocket's
# 64 MB mobile part, which sleeps, and the 32 MB of a MiSTer SDRAM board,
# a standard part with CKE tied high and DQM on A12:A11.
function(rp6502_fsdram_test host)
    cmake_parse_arguments(F "" "COL_W;EMRS;SREF;MIN_INIT_REF;CKE_TIED" "" ${ARGN})
    rp6502_add_module_test(fsdram_${host}
        SOURCES test_fsdram.cpp
        TOP tb_fsdram
        PREFIX Vtb_fsdram_${host}
        RTL ${RP6502_FPGA_CORE}/fpga_sdram.sv
            ${RP6502_FPGA_TB}/sdram_model.sv ${RP6502_FPGA_TB}/tb_fsdram.sv
        ARGS -GCOL_W=${F_COL_W} -GEMRS=${F_EMRS} -GSELF_REFRESH=${F_SREF}
            -GMIN_INIT_REF=${F_MIN_INIT_REF} -GCKE_TIED=${F_CKE_TIED}
        DEFS FSDRAM=Vtb_fsdram_${host}
            FSDRAM_H="Vtb_fsdram_${host}.h"
            FSDRAM_ROOT_H="Vtb_fsdram_${host}___024root.h"
            FSDRAM_COL_W=${F_COL_W} FSDRAM_SREF=${F_SREF}
        TIMEOUT 300)
endfunction()

rp6502_fsdram_test(pocket
    COL_W 10 EMRS 1 SREF 1 MIN_INIT_REF 2 CKE_TIED 0)
rp6502_fsdram_test(mister
    COL_W 9 EMRS 0 SREF 0 MIN_INIT_REF 8 CKE_TIED 1)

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

# The flat SAVE: folder's name rules, core/api/save.c, which the FPGA hosts
# build, with the Pocket's machine.h. It goes when they move to SAVE: as a
# volume.
rp6502_add_test(saverules
    SOURCES test_saverules.c ${RP6502_SRC}/core/api/save.c
    INCLUDES ${RP6502_SRC}/host/pocket ${RP6502_SRC} ${RP6502_GEN} ${RP6502_VENDOR}
    DEFS PICO_PROGRAM_NAME="RP6502-FPGA" RP6502_LOCALE=EN RP6502_EXFAT=0)
