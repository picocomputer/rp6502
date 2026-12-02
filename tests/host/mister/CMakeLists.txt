# The MiSTer's firmware C on the host: the sokol tree's.
if(RP6502_TEST_TREE STREQUAL "sokol")
    # sw/hps.c into the real HID drivers, as tests/host/pocket's apf test
    # has apf.c, with the MiSTer's machine.h.
    include(${RP6502_ROOT}/tests/host/fpga/hid.cmake)
    rp6502_fpga_hid_test(hps
        SOURCES test_hps.c ${RP6502_SRC}/host/mister/sw/hps.c
            ${RP6502_SRC}/core/hid/ps2.c
        HOST mister)

    # sw/sav.c on hps_io's SD slot as tb_mainsav.h's Main serves it, sw/ss.c
    # on the savestate slots, and fpga_host.h's clock and OSD settings
    # through time.c and cfg.c: the firmware's own C through mmio.h's seam,
    # tests/host/fpga/mmio_test.h, in milliseconds, where test_mister ran
    # each on the whole core.
    set_source_files_properties(test_msav.cpp PROPERTIES
        OBJECT_DEPENDS ${RP6502_SRC}/host/mister/tree/RP6502.sv)
    rp6502_add_test(msav HOST
        SOURCES test_msav.cpp
            ${RP6502_SRC}/host/mister/sw/sav.c
            ${RP6502_SRC}/host/mister/sw/ss.c
            ${RP6502_SRC}/host/fpga/sw/time.c
            ${RP6502_SRC}/host/fpga/sw/cfg.c
            ${RP6502_SRC}/core/tim/tim.c
            ${RP6502_SRC}/core/tim/tz.c
            ${RP6502_SRC}/core/sys/div64.c
            ${RP6502_SRC}/core/str/unicode.c ${RP6502_GEN}/unicode_oem.c
            ${RP6502_ROOT}/tests/host/fpga/mmio_test.c
        INCLUDES ${RP6502_SRC}/host/mister ${RP6502_GEN} ${RP6502_VENDOR}
            ${RP6502_ROOT}/tests/host/fpga
        DEFS RP6502_MMIO_TEST=1 PICO_PROGRAM_NAME="RP6502-FPGA"
            RP6502_LOCALE=EN ${RP6502_OSAL_FAT_SAVE_DEFINITIONS}
            RP6502_SV="${RP6502_SRC}/host/mister/tree/RP6502.sv")
    add_dependencies(test_msav rp6502_gen_c)
    return()
endif()

# The rest is the rtl tree's: the MiSTer's core and its parts, the MiSTer
# job's (RP6502_RTL_JOB).
rp6502_test_machine(mister _mister)
if(NOT _mister)
    return()
endif()
set_property(DIRECTORY APPEND PROPERTY LABELS mister)
set(MISTER_TB ${CMAKE_CURRENT_LIST_DIR})

rp6502_add_module_test(mvideo SHARDS 1
    TOP tb_mvideo
    RTL ${RP6502_SRC}/core/vga/scan/timing_pkg.sv
        ${RP6502_SRC}/core/vga/canvas_pkg.sv
        ${RP6502_SRC}/core/vga/scan/timing.sv
        ${RP6502_MISTER_CORE}/mister_video.sv
        ${MISTER_TB}/mister_bars.sv ${MISTER_TB}/tb_mvideo.sv
    ARGS ${MISTER_TB}/mvideo.vlt
    TIMEOUT 300)

# mister_mem in front of mister_ddr, the DDR3's port, as mister_core wires
# them (tb_mddr.sv), against tb_mainss.h's model of the Avalon slave and
# the terminator in front of it: the cache's line bursts, the staging
# store and its look-ahead, the boot loader's halfwords, window 6's reads
# and writes, and the port's order through the soft CPU's reset and
# sys_top's RESET, which reaches mister_ddr through mister_core's
# synchronizer.
rp6502_add_module_test(mddr
    TOP tb_mddr
    RTL ${RP6502_SRC}/core/riscv/mem_pkg.sv
        ${RP6502_ASSETS}/mister_version_pkg.sv
        ${RP6502_SRC}/core/sys/sync.sv
        ${RP6502_MISTER_CORE}/mister_ddr.sv
        ${RP6502_MISTER_CORE}/mister_mem.sv
        ${MISTER_TB}/tb_mddr.sv
    ARGS ${MISTER_TB}/mddr.vlt
    INCLUDES ${RP6502_GEN}
    DEPENDS rp6502_gen_c
    TIMEOUT 120)

# The tree's SDC files, the core's and the machine's, name only what the
# MiSTer RTL has.
rp6502_mister_rtl(MISTER_RTL)
set(MISTER_GATE_RTL --rtl ${RP6502_MISTER_TREE}/RP6502.sv)
foreach(src ${MISTER_RTL})
    list(APPEND MISTER_GATE_RTL --rtl ${src})
endforeach()
set(MISTER_GATE_SDC --sdc ${RP6502_MISTER_TREE}/RP6502.sdc)
foreach(sdc ${RP6502_RTL_SDC})
    list(APPEND MISTER_GATE_SDC --sdc ${sdc})
endforeach()
add_test(NAME sdc_filters_mister
    COMMAND ${RP6502_PYTHON} ${RP6502_SRC}/host/fpga/gen/sdc_gate.py
        ${MISTER_GATE_SDC} ${MISTER_GATE_RTL})
set_tests_properties(sdc_filters_mister PROPERTIES LABELS "gate;host.mister")

add_test(NAME mister_tree
    COMMAND ${RP6502_PYTHON} ${RP6502_SRC}/host/mister/gen/tree_gate.py
        --tree ${RP6502_MISTER_TREE} --pin ${RP6502_SRC}/host/mister/sys.pin)
set_tests_properties(mister_tree PROPERTIES LABELS "gate;host.mister")

# The DDR3's map in gen/version.py against the soft CPU's memory, CONF_STR,
# mister_mem and the firmware.
add_test(NAME mister_map
    COMMAND ${RP6502_PYTHON} ${RP6502_SRC}/host/mister/gen/mister_map_gate.py
        --version ${RP6502_SRC}/host/mister/gen/version.py
        --mmio ${RP6502_SRC}/host/fpga/sw/mmio.h
        --top ${RP6502_MISTER_TREE}/RP6502.sv
        --mem ${RP6502_MISTER_CORE}/mister_mem.sv
        --sw ${RP6502_SRC}/host/mister/sw)
set_tests_properties(mister_map PROPERTIES LABELS "gate;host.mister")

# The OSD's root page, CONF_STR as Main draws it: its opening lines, its
# rows within the menu's and every text line within a row.
add_test(NAME mister_osd
    COMMAND ${RP6502_PYTHON} ${RP6502_SRC}/host/mister/gen/osd_gate.py
        --version ${RP6502_SRC}/host/mister/gen/version.py
        --top ${RP6502_MISTER_TREE}/RP6502.sv)
set_tests_properties(mister_osd PROPERTIES LABELS "gate;host.mister")

rp6502_mister_sys(MISTER_SYS WANTS "the sys_sdc_names gate")
if(MISTER_SYS)
    add_test(NAME sys_sdc_names
        COMMAND ${RP6502_PYTHON} ${RP6502_SRC}/host/mister/gen/sys_sdc_gate.py
            --sdc ${MISTER_SYS}/sys_top.sdc ${MISTER_GATE_RTL})
    set_tests_properties(sys_sdc_names PROPERTIES LABELS "gate;host.mister")
endif()

# Every static and global of the MiSTer firmware's own units, its host's
# and the FPGA glue's, is in a row of its unit's savestate table, and
# every table of theirs that saves state is in the MiSTer's driver list,
# which core/sys/sst.c holds, so a savestate leaves nothing out. The core's
# units are the emu tree's sst_inventory's. src/host/fpga/sw.cmake writes
# sw_units_mister.json.
if(RP6502_SOFT_CPU)
    add_test(NAME sst_inventory_mister
        COMMAND ${RP6502_PYTHON} ${RP6502_ROOT}/tests/sst_inventory.py
            ${CMAKE_BINARY_DIR}/sw_units_mister.json ${RP6502_SRC} sw_units/)
    set_tests_properties(sst_inventory_mister PROPERTIES
        LABELS "gate;host.mister"
        ENVIRONMENT "SST_UNITS=host/mister/,host/fpga/,core/sys/sst.c")
endif()

# mister_core with the MiSTer firmware, boot.rom, sent through a model of
# sys_top's handshake and hps_io's download and SD slot, with Main's save
# on the slot as tb_mainsav.h serves it, and the DDR3, where everything of
# the core's is, its port and Main's side of it as tb_mainss.h serves
# them. It boots once, in Main's order, and forks each case from there
# (tests/bench/tb_fork.h). The debug console's cases boot the same
# firmware built with it, sw_bin_mister_dcon, and play the tool's part on
# its block in the DDR3.
if(RP6502_SOFT_CPU)
    rp6502_mister_sw(mister_dcon CONSOLE_DEBUG)
    rp6502_add_machine_test(mister FIRMWARE HOST mister JOBS 4
        TOP tb_mister
        SOURCES test_mister.cpp
        RTL ${RP6502_ASSETS}/mister_version_pkg.sv
            ${RP6502_MISTER_CORE}/mister_uart.sv
            ${RP6502_MISTER_CORE}/mister_video.sv
            ${RP6502_MISTER_CORE}/mister_ddr.sv
            ${RP6502_MISTER_CORE}/mister_mem.sv
            ${RP6502_MISTER_CORE}/mister_core.sv
            ${MISTER_TB}/tb_hps.sv ${MISTER_TB}/tb_mister.sv
        INCLUDES ${RP6502_SRC}/host/mister
        DEFS ROMS_DIR="${RP6502_TEST_CORPUS}" ARGV_ROM="${ARGV_ROM}"
            SAVGROW_ROM="${SAVGROW_ROM}" STORAGE_ROM="${STORAGE_ROM}"
            SLEEPFILE_ROM="${SLEEPFILE_ROM}" SLEEPASSET_ROM="${SLEEPASSET_ROM}"
            SW_BIN_DCON="${SW_BIN_MISTER_DCON}"
        DEPENDS rp6502_test_corpus argv_roms savgrow_roms storage_roms
            sleepfile_roms sleepasset_roms rp6502_gen_c sw_bin_mister_dcon
        TIMEOUT 1800)
endif()
