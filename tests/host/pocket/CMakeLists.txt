rp6502_add_test(apf
    SOURCES test_apf.c
        ${RP6502_SRC}/core/hid/hid.c
        ${RP6502_SRC}/core/hid/keyboard.c
        ${RP6502_SRC}/core/hid/key.c
        ${RP6502_SRC}/core/hid/layout.c
        ${RP6502_SRC}/core/hid/keymap.c
        ${RP6502_SRC}/core/hid/hostkey.c
        ${RP6502_SRC}/core/sys/event.c
        ${RP6502_SRC}/core/sys/event_pointer.c
        ${RP6502_SRC}/core/sys/event_pads.c
        ${RP6502_SRC}/core/hid/typed.c
        ${RP6502_SRC}/core/hid/vtkey.c
        ${RP6502_SRC}/core/sys/div64.c
        ${RP6502_SRC}/core/sys/ring.c
        ${RP6502_SRC}/core/hid/mouse.c
        ${RP6502_SRC}/core/hid/gamepad.c
        ${RP6502_SRC}/core/hid/tablet.c
        ${RP6502_SRC}/core/str/unicode.c
        ${RP6502_SRC}/core/str/str.c
        ${RP6502_SRC}/core/sys/config.c
        ${RP6502_SRC}/core/sys/timer.c
        ${RP6502_GEN}/layout_db.c ${RP6502_GEN}/unicode_oem.c
        ${RP6502_ROOT}/tests/host/fpga/hid_host.c
    INCLUDES ${RP6502_SRC}/host/pocket ${RP6502_SRC}
        ${RP6502_GEN}
    DEFS PICO_PROGRAM_NAME="RP6502-FPGA" RP6502_LOCALE=EN RP6502_EXFAT=0)
add_dependencies(test_apf rp6502_gen_c)

rp6502_add_test(pproc
    SOURCES test_pproc.c
        ${RP6502_SRC}/host/fpga/sw/proc.c
        ${RP6502_SRC}/core/api/proc.c
        ${RP6502_SRC}/core/api/arg.c
        ${RP6502_SRC}/core/ria/regs.c
    INCLUDES ${RP6502_SRC}/host/pocket ${RP6502_GEN})
add_dependencies(test_pproc rp6502_gen_c)

set(POCKET_TB ${CMAKE_CURRENT_LIST_DIR})
set(POCKET_STACK
    ${RP6502_ASSETS}/pocket_version_pkg.sv
    ${RP6502_POCKET_CORE}/pocket_fifo.sv
    ${RP6502_POCKET_CORE}/pocket_video.sv
    ${RP6502_POCKET_CORE}/pocket_i2s.sv
    ${RP6502_FPGA_RTL}
    ${RP6502_POCKET_CORE}/pocket_bridge.sv
    ${RP6502_POCKET_CORE}/pocket_file.sv
    ${RP6502_POCKET_CORE}/pocket_sst.sv
    ${RP6502_POCKET_CORE}/pocket_link.sv
    ${RP6502_POCKET_CORE}/pocket_core.sv
    ${RP6502_FPGA_TB}/sdram_model.sv
    ${POCKET_TB}/tb_pocket.sv)

rp6502_add_module_test(fifo
    TOP pocket_fifo
    RTL ${RP6502_POCKET_CORE}/pocket_fifo.sv
    TIMEOUT 120)

rp6502_add_module_test(psst
    TOP tb_psst
    RTL ${RP6502_ASSETS}/pocket_version_pkg.sv
        ${RP6502_POCKET_CORE}/pocket_sst.sv
        ${RP6502_FPGA_CORE}/fpga_sdram.sv
        ${RP6502_VENDOR}/openfpga_rp6502/core_bridge_cmd.v
        ${RP6502_FPGA_TB}/sdram_model.sv ${POCKET_TB}/tb_psst.sv
    INCLUDES ${RP6502_GEN}
    ARGS ${RP6502_BENCH}/apf.vlt
    DEPENDS rp6502_gen_assets rp6502_gen_c
    TIMEOUT 300)

rp6502_add_module_test(pdbglog
    TOP pocket_dbglog
    RTL ${RP6502_POCKET_CORE}/pocket_fifo.sv
        ${RP6502_POCKET_CORE}/pocket_dbglog.sv
    TIMEOUT 120)

rp6502_add_module_test(plink
    TOP pocket_link
    RTL ${RP6502_POCKET_CORE}/pocket_link.sv
    SOURCES test_plink.cpp ${RP6502_SRC}/host/pocket/sw/link_frame.c
    INCLUDES ${RP6502_SRC}/host/pocket/sw
    TIMEOUT 120)

rp6502_add_module_test(pvideo
    TOP pocket_video
    RTL ${RP6502_SRC}/core/vga/canvas_pkg.sv
        ${RP6502_POCKET_CORE}/pocket_fifo.sv
        ${RP6502_POCKET_CORE}/pocket_video.sv
    TIMEOUT 120)

rp6502_add_module_test(pi2s
    TOP pocket_i2s
    RTL ${RP6502_POCKET_CORE}/pocket_fifo.sv
        ${RP6502_POCKET_CORE}/pocket_i2s.sv
    TIMEOUT 120)

rp6502_add_module_test(pbridge
    TOP tb_pbridge
    RTL ${RP6502_POCKET_CORE}/pocket_fifo.sv
        ${RP6502_FPGA_CORE}/fpga_sdram.sv
        ${RP6502_POCKET_CORE}/pocket_bridge.sv
        ${RP6502_FPGA_TB}/sdram_model.sv ${POCKET_TB}/tb_pbridge.sv
    TIMEOUT 300)

# The whole-core tests start from snapshots of a machine that has booted,
# which they keep in snap/ under this folder's build folder. How the
# snapshots work, and what a test must do to keep them right, is in
# tests/bench/tb_snap.h.
if(RP6502_SOFT_CPU)
    rp6502_add_machine_test(pocket FIRMWARE SPLIT SAVABLE
        TOP tb_pocket
        RTL ${POCKET_STACK}
        DEFS ROMS_DIR="${RP6502_TEST_CORPUS}"
        TIMEOUT 1200)

    rp6502_add_machine_test(psleep FIRMWARE SPLIT SAVABLE
        TOP tb_pocket
        RTL ${POCKET_STACK}
        DEFS FILE_ROM="${FILE_ROM}" AUD_SST_ROM="${AUD_SST_ROM}"
            AUD_SST_ODD_ROM="${AUD_SST_ODD_ROM}"
            SLEEPFILE_ROM="${SLEEPFILE_ROM}"
            SLEEPASSET_ROM="${SLEEPASSET_ROM}" WAKECLK_ROM="${WAKECLK_ROM}"
        DEPENDS file_roms aud_roms sleepfile_roms sleepasset_roms wakeclk_roms
        TIMEOUT 1200)

    rp6502_add_machine_test(pfile FIRMWARE SPLIT SAVABLE
        TOP tb_pocket
        RTL ${POCKET_STACK}
        DEFS FILE_ROM="${FILE_ROM}" FSTEST_ROM="${FSTEST_ROM}"
            ARGV_ROM="${ARGV_ROM}" SLEEPFILE_ROM="${SLEEPFILE_ROM}"
        DEPENDS file_roms fstest_roms argv_roms sleepfile_roms
        TIMEOUT 1200)
endif()

# Every static and global of the firmware's units is in a row of its unit's
# savestate table, and every table that saves state is in the Pocket's
# driver list. src/host/fpga/sw.cmake writes sw_units_pocket.json.
if(RP6502_SOFT_CPU)
    add_test(NAME sst_inventory_pocket
        COMMAND ${RP6502_PYTHON} ${RP6502_ROOT}/tests/sst_inventory.py
            ${CMAKE_BINARY_DIR}/sw_units_pocket.json ${RP6502_SRC} sw_units/)
    set_tests_properties(sst_inventory_pocket PROPERTIES
        LABELS "gate;host.pocket")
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
        --mem ${RP6502_SRC}/core/riscv/mem_pkg.sv
        --sst ${RP6502_POCKET_CORE}/pocket_sst.sv
        --top ${RP6502_SRC}/host/pocket/core/core_top.sv
        --core ${RP6502_POCKET_CORE}/pocket_core.sv
        --stage ${RP6502_FPGA_CORE}/fpga_stage.sv
        --bridge ${RP6502_POCKET_CORE}/pocket_bridge.sv
        --link ${RP6502_SRC}/host/fpga/sw/link.ld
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
        --rtl-dir ${RP6502_FPGA_CORE}
        --rtl-dir ${RP6502_VENDOR}/hazard3/hdl
        --rtl-dir ${RP6502_VENDOR}/openfpga/src/fpga)
    add_test(NAME sdc_filters
        COMMAND ${RP6502_PYTHON}
            ${RP6502_SRC}/host/fpga/gen/sdc_gate.py
            --sdc ${RP6502_RTL_SDC}
            --sdc ${RP6502_SRC}/host/pocket/quartus/pocket.sdc
            ${SDC_GATE_RTL})
    set_tests_properties(sdc_filters PROPERTIES LABELS "gate;host.pocket")
else()
    message(WARNING "openfpga template absent -- timing constraint gate skipped.")
endif()
