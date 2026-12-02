# The Pocket's firmware C on the host: the sokol tree's.
if(RP6502_TEST_TREE STREQUAL "sokol")
    # sw/apf.c into the real HID drivers, with the Pocket's machine.h.
    include(${RP6502_ROOT}/tests/host/fpga/hid.cmake)
    rp6502_fpga_hid_test(apf
        SOURCES test_apf.c ${RP6502_SRC}/host/pocket/sw/apf.c
        HOST pocket)

    rp6502_add_test(pproc
        SOURCES test_pproc.c
            ${RP6502_SRC}/host/fpga/sw/proc.c
            ${RP6502_SRC}/core/api/proc.c
            ${RP6502_SRC}/core/api/arg.c
            ${RP6502_SRC}/core/ria/regs.c
            ${RP6502_SRC}/core/rom/nodrive.c
            ${RP6502_SRC}/core/str/path.c
        INCLUDES ${RP6502_SRC}/host/pocket ${RP6502_GEN})
    add_dependencies(test_pproc rp6502_gen_c)

    # sw/sav.c through sw/fs.c's file commands to tb_apfcard.h's card,
    # sw/sleep.c's savestate answers, and fpga_host.h's clock and menu
    # settings through time.c and cfg.c: the firmware's own C through
    # mmio.h's seam, tests/host/fpga/mmio_test.h, in milliseconds, where
    # test_pfile ran each on the whole core.
    rp6502_add_test(psav HOST
        SOURCES test_psav.cpp
            ${RP6502_SRC}/host/pocket/sw/sav.c
            ${RP6502_SRC}/host/pocket/sw/fs.c
            ${RP6502_SRC}/host/pocket/sw/sleep.c
            ${RP6502_SRC}/host/fpga/sw/stage.c
            ${RP6502_SRC}/host/fpga/sw/time.c
            ${RP6502_SRC}/host/fpga/sw/cfg.c
            ${RP6502_SRC}/core/tim/tim.c
            ${RP6502_SRC}/core/tim/tz.c
            ${RP6502_SRC}/core/sys/div64.c
            ${RP6502_SRC}/core/str/unicode.c ${RP6502_GEN}/unicode_oem.c
            ${RP6502_ROOT}/tests/host/fpga/mmio_test.c
        INCLUDES ${RP6502_SRC}/host/pocket ${RP6502_GEN} ${RP6502_VENDOR}
            ${RP6502_ROOT}/tests/host/fpga
        DEFS RP6502_MMIO_TEST=1 PICO_PROGRAM_NAME="RP6502-FPGA"
            RP6502_LOCALE=EN ${RP6502_OSAL_FAT_SAVE_DEFINITIONS})
    add_dependencies(test_psav rp6502_gen_c)
    return()
endif()

# The rest is the rtl tree's: the Pocket's core and its parts, the Pocket
# job's (RP6502_RTL_JOB).
rp6502_test_machine(pocket _pocket)
if(NOT _pocket)
    return()
endif()
set_property(DIRECTORY APPEND PROPERTY LABELS pocket)
set(POCKET_TB ${CMAKE_CURRENT_LIST_DIR})
# Every crossing goes through the machine's synchronizer, which a module
# test lists itself; a machine test has it with the machine's RTL.
set(RP6502_SYNC ${RP6502_SRC}/core/sys/sync.sv)
set(POCKET_STACK
    ${RP6502_ASSETS}/pocket_version_pkg.sv
    ${RP6502_POCKET_CORE}/pocket_fifo.sv
    ${RP6502_POCKET_CORE}/pocket_word.sv
    ${RP6502_POCKET_CORE}/pocket_video.sv
    ${RP6502_POCKET_CORE}/pocket_i2s.sv
    ${RP6502_POCKET_CORE}/pocket_sdram.sv
    ${RP6502_POCKET_CORE}/pocket_stage.sv
    ${RP6502_POCKET_CORE}/pocket_bridge.sv
    ${RP6502_POCKET_CORE}/pocket_file.sv
    ${RP6502_POCKET_CORE}/pocket_sst.sv
    ${RP6502_POCKET_CORE}/pocket_link.sv
    ${RP6502_POCKET_CORE}/pocket_core.sv
    ${POCKET_TB}/sdram_model.sv
    ${POCKET_TB}/tb_pocket.sv)

# pocket_sdram and the chip model, the Pocket's 64 MB mobile part, which
# sleeps.
rp6502_add_module_test(psdram
    TOP tb_psdram
    RTL ${RP6502_POCKET_CORE}/pocket_sdram.sv
        ${POCKET_TB}/sdram_model.sv ${POCKET_TB}/tb_psdram.sv
    TIMEOUT 300)

rp6502_add_module_test(fifo
    TOP pocket_fifo
    RTL ${RP6502_SYNC} ${RP6502_POCKET_CORE}/pocket_fifo.sv
    TIMEOUT 120)

rp6502_add_module_test(psst
    TOP tb_psst
    RTL ${RP6502_ASSETS}/pocket_version_pkg.sv ${RP6502_SYNC}
        ${RP6502_POCKET_CORE}/pocket_sst.sv
        ${RP6502_POCKET_CORE}/pocket_sdram.sv
        ${RP6502_VENDOR}/openfpga_rp6502/core_bridge_cmd.v
        ${POCKET_TB}/sdram_model.sv ${POCKET_TB}/tb_psst.sv
    INCLUDES ${RP6502_GEN}
    ARGS ${RP6502_BENCH}/apf.vlt
    DEPENDS rp6502_gen_assets rp6502_gen_c
    TIMEOUT 300)

rp6502_add_module_test(plink
    TOP pocket_link
    RTL ${RP6502_SYNC} ${RP6502_POCKET_CORE}/pocket_link.sv
    SOURCES test_plink.cpp ${RP6502_SRC}/core/com/link_frame.c
    TIMEOUT 120)

# The debug console's proxy, core/com/dcon_link.c, on the link port, with
# rings small enough to wrap.
rp6502_add_module_test(pdcon
    TOP pocket_link
    RTL ${RP6502_SYNC} ${RP6502_POCKET_CORE}/pocket_link.sv
    SOURCES test_pdcon.cpp ${RP6502_SRC}/core/com/dcon.c
        ${RP6502_SRC}/core/com/dcon_link.c ${RP6502_SRC}/core/com/link_frame.c
    INCLUDES ${RP6502_SRC}/host/sokol
    DEFS RP6502_CONSOLE_DEBUG=1 RP6502_CONSOLE_DEBUG_OUT=64
        RP6502_CONSOLE_DEBUG_IN=16
    TIMEOUT 120)

rp6502_add_module_test(pvideo
    TOP pocket_video
    RTL ${RP6502_SRC}/core/vga/canvas_pkg.sv ${RP6502_SYNC}
        ${RP6502_POCKET_CORE}/pocket_fifo.sv
        ${RP6502_POCKET_CORE}/pocket_video.sv
    TIMEOUT 120)

rp6502_add_module_test(pi2s
    TOP pocket_i2s
    RTL ${RP6502_SYNC} ${RP6502_POCKET_CORE}/pocket_fifo.sv
        ${RP6502_POCKET_CORE}/pocket_i2s.sv
    TIMEOUT 120)

rp6502_add_module_test(pbridge
    TOP tb_pbridge
    RTL ${RP6502_SYNC} ${RP6502_POCKET_CORE}/pocket_fifo.sv
        ${RP6502_POCKET_CORE}/pocket_word.sv
        ${RP6502_POCKET_CORE}/pocket_sdram.sv
        ${RP6502_POCKET_CORE}/pocket_bridge.sv
        ${POCKET_TB}/sdram_model.sv ${POCKET_TB}/tb_pbridge.sv
    TIMEOUT 300)

# The whole-core tests start from snapshots of a machine that has booted,
# which they keep in snap/ under this folder's build folder. How the
# snapshots work, and what a test must do to keep them right, is in
# tests/bench/tb_snap.h.
if(RP6502_SOFT_CPU)
    rp6502_add_machine_test(pocket FIRMWARE SAVABLE SHARDS 1
        TOP tb_pocket
        RTL ${POCKET_STACK}
        DEFS ROMS_DIR="${RP6502_TEST_CORPUS}"
        DEPENDS rp6502_test_corpus
        TIMEOUT 1200)

    rp6502_add_machine_test(psleep FIRMWARE SAVABLE SHARDS 2
        TOP tb_pocket
        RTL ${POCKET_STACK}
        DEFS FILE_ROM="${FILE_ROM}" AUD_SST_ROM="${AUD_SST_ROM}"
            AUD_SST_ODD_ROM="${AUD_SST_ODD_ROM}" SLEEPCP_ROM="${SLEEPCP_ROM}"
            WAKECLK_ROM="${WAKECLK_ROM}"
        DEPENDS file_roms aud_roms sleepfile_roms wakeclk_roms
        TIMEOUT 1200)

    rp6502_add_machine_test(pfile FIRMWARE SAVABLE SHARDS 3
        TOP tb_pocket
        RTL ${POCKET_STACK}
        DEFS FILETEST_ROM="${FILETEST_ROM}"
            ARGV_ROM="${ARGV_ROM}" SLEEPFILE_ROM="${SLEEPFILE_ROM}"
        DEPENDS filetest_roms argv_roms sleepfile_roms
        TIMEOUT 1500)
endif()

# Every static and global of the Pocket's own units, its firmware glue's
# and the FPGA glue's, is in a row of its unit's savestate table, and every
# table of theirs that saves state is in the Pocket's driver list, which
# core/sys/sst.c holds, so a savestate leaves nothing out. The core's units
# are the emu tree's sst_inventory's. src/host/fpga/sw.cmake writes
# sw_units_pocket.json.
if(RP6502_SOFT_CPU)
    add_test(NAME sst_inventory_pocket
        COMMAND ${RP6502_PYTHON} ${RP6502_ROOT}/tests/sst_inventory.py
            ${CMAKE_BINARY_DIR}/sw_units_pocket.json ${RP6502_SRC} sw_units/)
    set_tests_properties(sst_inventory_pocket PROPERTIES
        LABELS "gate;host.pocket"
        ENVIRONMENT "SST_UNITS=host/pocket/,host/fpga/,core/sys/sst.c")
endif()

add_test(NAME rbf_r
    COMMAND ${RP6502_PYTHON}
        ${RP6502_SRC}/host/pocket/gen/rbf_r_gen.py --check)
set_tests_properties(rbf_r PROPERTIES LABELS "gate;host.pocket")

set(POCKET_CORE_JSON ${RP6502_SRC}/host/pocket/dist/Cores/Rumbledethumps.RP6502)
add_test(NAME layout_json
    COMMAND ${RP6502_PYTHON} ${RP6502_SRC}/core/hid/layout.py
        --check-interact ${POCKET_CORE_JSON}/interact.json)
set_tests_properties(layout_json PROPERTIES LABELS "gate;host.pocket")
add_test(NAME stage_map
    COMMAND ${RP6502_PYTHON}
        ${RP6502_SRC}/host/pocket/gen/stage_map_gate.py
        --data ${POCKET_CORE_JSON}/data.json
        --mmio ${RP6502_SRC}/host/fpga/sw/mmio.h
        --mmio ${RP6502_SRC}/host/pocket/sw/bridge.h
        --bench ${RP6502_ROOT}/tests/bench/tb_stage.h
        --sst ${RP6502_POCKET_CORE}/pocket_sst.sv
        --top ${RP6502_SRC}/host/pocket/core/core_top.sv
        --core ${RP6502_POCKET_CORE}/pocket_core.sv
        --bridge ${RP6502_POCKET_CORE}/pocket_bridge.sv
        --stage ${RP6502_POCKET_CORE}/pocket_stage.sv
        --sdram ${RP6502_POCKET_CORE}/pocket_sdram.sv
        --version ${RP6502_SRC}/host/pocket/gen/version.py)
set_tests_properties(stage_map PROPERTIES LABELS "gate;host.pocket")

rp6502_submodule(vendor/openfpga SENTINEL src/fpga/ap_core.qsf
    WANTS "the timing constraint gate" OPTIONAL RESULT RP6502_HAVE_APF_RTL)
if(RP6502_HAVE_APF_RTL)
    set(SDC_GATE_RTL)
    foreach(src ${RP6502_RTL_SOURCES})
        list(APPEND SDC_GATE_RTL --rtl ${src})
    endforeach()
    list(APPEND SDC_GATE_RTL
        --rtl-dir ${RP6502_POCKET_CORE}
        --rtl-dir ${RP6502_VENDOR}/hazard3/hdl
        --rtl-dir ${RP6502_VENDOR}/openfpga/src/fpga)
    set(SDC_GATE_SDC)
    foreach(sdc ${RP6502_RTL_SDC} ${RP6502_SRC}/host/pocket/quartus/pocket.sdc)
        list(APPEND SDC_GATE_SDC --sdc ${sdc})
    endforeach()
    add_test(NAME sdc_filters_pocket
        COMMAND ${RP6502_PYTHON}
            ${RP6502_SRC}/host/fpga/gen/sdc_gate.py
            ${SDC_GATE_SDC} ${SDC_GATE_RTL})
    set_tests_properties(sdc_filters_pocket PROPERTIES LABELS "gate;host.pocket")
else()
    message(WARNING "openfpga template absent -- timing constraint gate skipped.")
endif()
