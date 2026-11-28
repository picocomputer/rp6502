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

# sw/hps.c into the real HID drivers, as tests/host/pocket's apf test has
# apf.c, with the MiSTer's machine.h.
rp6502_add_test(hps
    SOURCES test_hps.c
        ${RP6502_SRC}/core/hid/hid.c
        ${RP6502_SRC}/core/hid/ps2.c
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
    INCLUDES ${RP6502_SRC}/host/mister ${RP6502_SRC}
        ${RP6502_GEN}
    DEFS PICO_PROGRAM_NAME="RP6502-FPGA" RP6502_LOCALE=EN RP6502_EXFAT=0)
add_dependencies(test_hps rp6502_gen_c)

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
# MiSTer's driver list, as on the Pocket, so the savestates to come find
# nothing left out. src/host/fpga/sw.cmake writes sw_units_mister.json.
if(RP6502_SOFT_CPU)
    add_test(NAME sst_inventory_mister
        COMMAND ${RP6502_PYTHON} ${RP6502_ROOT}/tests/sst_inventory.py
            ${CMAKE_BINARY_DIR}/sw_units_mister.json ${RP6502_SRC} sw_units/)
    set_tests_properties(sst_inventory_mister PROPERTIES
        LABELS "gate;host.mister")
endif()

# mister_core with the MiSTer firmware, boot.rom, sent through a model of
# sys_top's handshake and hps_io's download, into the SDRAM board's
# geometry. How the snapshots work is in tests/bench/tb_snap.h.
if(RP6502_SOFT_CPU)
    rp6502_add_machine_test(mister FIRMWARE HOST mister SPLIT SAVABLE
        TOP tb_mister
        RTL ${RP6502_ASSETS}/mister_version_pkg.sv
            ${RP6502_FPGA_RTL}
            ${RP6502_MISTER_CORE}/mister_uart.sv
            ${RP6502_MISTER_CORE}/mister_video.sv
            ${RP6502_MISTER_CORE}/mister_core.sv
            ${RP6502_FPGA_TB}/sdram_model.sv
            ${MISTER_TB}/tb_hps.sv ${MISTER_TB}/tb_mister.sv
        DEFS ROMS_DIR="${RP6502_TEST_CORPUS}" ARGV_ROM="${ARGV_ROM}"
        DEPENDS argv_roms
        TIMEOUT 1200)
endif()
