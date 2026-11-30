set(MISTER_TB ${CMAKE_CURRENT_LIST_DIR})

rp6502_add_module_test(mvideo SPLIT
    TOP tb_mvideo
    RTL ${RP6502_SRC}/core/vga/scan/timing_pkg.sv
        ${RP6502_SRC}/core/vga/canvas_pkg.sv
        ${RP6502_SRC}/core/vga/scan/timing.sv
        ${RP6502_MISTER_CORE}/mister_video.sv
        ${MISTER_TB}/mister_bars.sv ${MISTER_TB}/tb_mvideo.sv
    ARGS ${MISTER_TB}/mvideo.vlt
    TIMEOUT 300)

# mister_ddr, the DDR3's port, against a model of the Avalon slave: window
# 6's reads and writes with their byte enables and stalls, and window 5's
# savestate words while window 6 is busy, which the arbiter keeps whole and
# in order.
rp6502_add_module_test(mddr
    TOP mister_ddr
    RTL ${RP6502_ASSETS}/mister_version_pkg.sv
        ${RP6502_MISTER_CORE}/mister_ddr.sv
    INCLUDES ${RP6502_GEN}
    DEPENDS rp6502_gen_c
    TIMEOUT 120)

# sw/hps.c into the real HID drivers, as tests/host/pocket's apf test has
# apf.c, with the MiSTer's machine.h.
include(${RP6502_ROOT}/tests/host/fpga/hid.cmake)
rp6502_fpga_hid_test(hps
    SOURCES test_hps.c ${RP6502_SRC}/core/hid/ps2.c
    HOST mister)

# The tree's SDC files, the core's and the machine's wiring.sdc, name only
# what the MiSTer RTL has.
rp6502_mister_rtl(MISTER_RTL)
set(MISTER_GATE_RTL --rtl ${RP6502_MISTER_TREE}/RP6502.sv)
foreach(src ${MISTER_RTL})
    list(APPEND MISTER_GATE_RTL --rtl ${src})
endforeach()
add_test(NAME sdc_filters_mister
    COMMAND ${RP6502_PYTHON} ${RP6502_SRC}/host/fpga/gen/sdc_gate.py
        --sdc ${RP6502_MISTER_TREE}/RP6502.sdc --sdc ${RP6502_RTL_SDC}
        ${MISTER_GATE_RTL})
set_tests_properties(sdc_filters_mister PROPERTIES LABELS "gate;host.mister")

add_test(NAME mister_tree
    COMMAND ${RP6502_PYTHON} ${RP6502_SRC}/host/mister/gen/tree_gate.py
        --tree ${RP6502_MISTER_TREE} --pin ${RP6502_SRC}/host/mister/sys.pin)
set_tests_properties(mister_tree PROPERTIES LABELS "gate;host.mister")

rp6502_mister_sys(MISTER_SYS WANTS "the sys_sdc_names gate")
if(MISTER_SYS)
    add_test(NAME sys_sdc_names
        COMMAND ${RP6502_PYTHON} ${RP6502_SRC}/host/mister/gen/sys_sdc_gate.py
            --sdc ${MISTER_SYS}/sys_top.sdc ${MISTER_GATE_RTL})
    set_tests_properties(sys_sdc_names PROPERTIES LABELS "gate;host.mister")
endif()

# Every static and global of the MiSTer firmware's units is in a row of its
# unit's savestate table, and every table that saves state is in the
# MiSTer's driver list, as on the Pocket, so a savestate leaves nothing
# out. src/host/fpga/sw.cmake writes sw_units_mister.json.
if(RP6502_SOFT_CPU)
    add_test(NAME sst_inventory_mister
        COMMAND ${RP6502_PYTHON} ${RP6502_ROOT}/tests/sst_inventory.py
            ${CMAKE_BINARY_DIR}/sw_units_mister.json ${RP6502_SRC} sw_units/)
    set_tests_properties(sst_inventory_mister PROPERTIES
        LABELS "gate;host.mister")
endif()

# mister_core with the MiSTer firmware, boot.rom, sent through a model of
# sys_top's handshake and hps_io's download and SD slot, into the SDRAM
# board's geometry, with Main's save on the slot as tb_mainsav.h serves
# it, and its savestate slots in the DDR3 as tb_mainss.h serves them. The
# bench lays fresh volumes down from SAVE:'s template, so it links
# sav_template.c with the MiSTer's machine.h and FatFs settings, in
# tb_savvol.c. How the snapshots work is in tests/bench/tb_snap.h. The
# debug console's cases boot the same firmware built with it,
# sw_bin_mister_dcon, and play the tool's part on its block in the DDR3.
if(RP6502_SOFT_CPU)
    rp6502_mister_sw(mister_dcon CONSOLE_DEBUG)
    include(${RP6502_SRC}/host/mister/fatfs.cmake)
    set_source_files_properties(${RP6502_GEN}/sav_template.c PROPERTIES GENERATED TRUE)
    rp6502_add_machine_test(mister FIRMWARE HOST mister SPLIT SAVABLE
        TOP tb_mister
        SOURCES test_mister.cpp ${MISTER_TB}/tb_savvol.c ${RP6502_GEN}/sav_template.c
        RTL ${RP6502_ASSETS}/mister_version_pkg.sv
            ${RP6502_FPGA_RTL}
            ${RP6502_MISTER_CORE}/mister_uart.sv
            ${RP6502_MISTER_CORE}/mister_video.sv
            ${RP6502_MISTER_CORE}/mister_ddr.sv
            ${RP6502_MISTER_CORE}/mister_core.sv
            ${RP6502_FPGA_TB}/sdram_model.sv
            ${MISTER_TB}/tb_hps.sv ${MISTER_TB}/tb_mister.sv
        INCLUDES ${RP6502_SRC}/host/mister ${RP6502_VENDOR}
        DEFS ROMS_DIR="${RP6502_TEST_CORPUS}" ARGV_ROM="${ARGV_ROM}"
            SAVGROW_ROM="${SAVGROW_ROM}" SAVFAR_ROM="${SAVFAR_ROM}"
            FILETEST_ROM="${FILETEST_ROM}" SLEEPFILE_ROM="${SLEEPFILE_ROM}"
            SLEEPHELD_ROM="${SLEEPHELD_ROM}"
            SW_BIN_DCON="${SW_BIN_MISTER_DCON}"
            ${RP6502_MISTER_FATFS_DEFINITIONS}
        DEPENDS argv_roms savgrow_roms filetest_roms sleepfile_roms
            rp6502_gen_c sw_bin_mister_dcon
        TIMEOUT 1200)

    # What filetest.rp6502 printed in mister.the_whole_drive_conforms,
    # judged by tests/filetest/expect.py.
    add_test(NAME filetest.mister-rtl
        COMMAND ${RP6502_PYTHON} ${RP6502_TESTS_DIR}/filetest/run.py
            judge --machine mister-rtl ${CMAKE_CURRENT_BINARY_DIR}/filetest.log)
    set_tests_properties(mister.the_whole_drive_conforms PROPERTIES
        FIXTURES_SETUP filetest_mister_log)
    set_tests_properties(filetest.mister-rtl PROPERTIES
        FIXTURES_REQUIRED filetest_mister_log
        TIMEOUT 60
        LABELS "script;host.mister")
endif()
