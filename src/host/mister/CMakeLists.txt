cmake_minimum_required(VERSION 3.21)

project(rp6502-mister NONE)

include(${CMAKE_CURRENT_LIST_DIR}/../../core/build.cmake)

include(${RP6502_ROOT}/version.cmake)

include(${CMAKE_CURRENT_LIST_DIR}/machine.cmake)
include(${RP6502_SRC}/core/rtl.cmake)
# The firmware, sw_bin_mister, is the release's boot.rom.
include(${CMAKE_CURRENT_LIST_DIR}/sw.cmake)
include(${RP6502_SRC}/host/fpga/quartus.cmake)
# The core is built with Quartus 17.0.2 Lite, as MiSTer's maintainers
# build, and as the Pocket is. Another Quartus is left out rather than fit
# with.
rp6502_quartus_tools(QUARTUS HINTS $ENV{HOME}/intelFPGA_lite/17.0/quartus/bin
    VERSION "Version 17\\.0\\.2 ")

rp6502_mister_rtl(MISTER_RTL)

# The OSD's version line, mister_stamp_pkg, which gen/stamp.py writes and
# the tree carries in rtl/ beside the rest. A release, a CI build and a
# build given a commit show version.cmake's stamp, the welcome screen's.
# A developer's build has only a time for a stamp, which every configure
# makes anew and would bring a fit with it, so its line says it is a
# development build; the welcome screen gives its firmware's time and
# the core's V line its fit's date.
if(RP6502_VERSION_VALUE OR RP6502_CI_VALUE OR RP6502_GIT_VALUE)
    set(MISTER_OSD_VERSION "${RP6502_VERSION_STAMP}")
else()
    set(MISTER_OSD_VERSION "Development build")
endif()
set(MISTER_STAMP_PKG ${RP6502_ASSETS}/mister_stamp_pkg.sv)
add_custom_command(OUTPUT ${MISTER_STAMP_PKG}
    COMMAND ${RP6502_PYTHON} ${CMAKE_CURRENT_LIST_DIR}/gen/stamp.py
        --version "${MISTER_OSD_VERSION}" --out ${MISTER_STAMP_PKG}
    DEPENDS ${CMAKE_CURRENT_LIST_DIR}/gen/stamp.py
        ${CMAKE_CURRENT_LIST_DIR}/gen/version.py
        ${RP6502_SRC}/host/fpga/gen/version.py
        ${RP6502_SRC}/core/def/tz.def ${RP6502_PYTHON_LIBS}
    COMMENT "Stamping the MiSTer OSD's version"
    VERBATIM)
list(APPEND MISTER_RTL ${MISTER_STAMP_PKG})

rp6502_mister_sys(MISTER_SYS WANTS "every MiSTer target")
if(NOT MISTER_SYS)
    return()
endif()

# The tree is exported in Template_MiSTer's shape, as a MiSTer-devel
# maintainer would check it out: sys/ as upstream has it, the hand-written
# RP6502.qpf, .qsf, .sdc and .sv and the wizard's PLL from tree/, the RTL
# in one flat rtl/, and files.qip listing what the project reads.
set(E ${CMAKE_BINARY_DIR}/RP6502_MiSTer)
set(EXPORT_STAMP ${CMAKE_BINARY_DIR}/export.stamp)

# The core's SDC files: the machine's, which rtl/ holds beside its RTL,
# then the core's own.
set(MISTER_SDC)
foreach(sdc ${RP6502_RTL_SDC})
    get_filename_component(name ${sdc} NAME)
    list(APPEND MISTER_SDC rtl/${name})
endforeach()
list(APPEND MISTER_SDC RP6502.sdc)
set(QIP_LINES)
foreach(src ${MISTER_RTL})
    get_filename_component(name ${src} NAME)
    if(src MATCHES "\\.sv$")
        list(APPEND QIP_LINES "set_global_assignment -name SYSTEMVERILOG_FILE rtl/${name}")
    else()
        list(APPEND QIP_LINES "set_global_assignment -name VERILOG_FILE rtl/${name}")
    endif()
endforeach()
foreach(inc ${RP6502_RTL_INCLUDES})
    get_filename_component(name ${inc} NAME)
    list(APPEND QIP_LINES "set_global_assignment -name SOURCE_FILE rtl/${name}")
endforeach()
foreach(sdc ${MISTER_SDC})
    list(APPEND QIP_LINES "set_global_assignment -name SDC_FILE ${sdc}")
endforeach()
list(APPEND QIP_LINES "set_global_assignment -name SYSTEMVERILOG_FILE RP6502.sv")
string(REPLACE ";" "\n" QIP_TEXT "${QIP_LINES}")
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/files.qip CONTENT "${QIP_TEXT}\n")

file(GLOB_RECURSE TREE_FILES CONFIGURE_DEPENDS ${RP6502_MISTER_TREE}/*)
file(GLOB_RECURSE SYS_FILES ${MISTER_SYS}/*)
set(SDC_GATE_ARGS)
foreach(sdc ${MISTER_SDC})
    list(APPEND SDC_GATE_ARGS --sdc ${E}/${sdc})
endforeach()
add_custom_command(OUTPUT ${EXPORT_STAMP}
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${E}
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${MISTER_SYS} ${E}/sys
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${RP6502_MISTER_TREE} ${E}
    COMMAND ${CMAKE_COMMAND} -E copy ${MISTER_RTL} ${RP6502_RTL_INCLUDES}
        ${RP6502_RTL_SDC} ${E}/rtl
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_BINARY_DIR}/files.qip
        ${E}/files.qip
    COMMAND ${RP6502_PYTHON} ${RP6502_SRC}/host/fpga/gen/sdc_gate.py
        ${SDC_GATE_ARGS} --rtl ${E}/RP6502.sv --rtl-dir ${E}/rtl
    COMMAND ${CMAKE_COMMAND} -E touch ${EXPORT_STAMP}
    DEPENDS ${MISTER_RTL} ${RP6502_RTL_INCLUDES} ${RP6502_RTL_SDC}
        ${TREE_FILES} ${SYS_FILES}
        ${CMAKE_BINARY_DIR}/files.qip
        ${RP6502_SRC}/host/fpga/gen/sdc_gate.py ${RP6502_PYTHON_LIBS}
    COMMENT "Exporting the MiSTer tree"
    VERBATIM)
add_custom_target(mister_export DEPENDS ${EXPORT_STAMP})

# mister_elab analyses and elaborates the exported tree, which takes
# seconds, in a fresh copy. Quartus rewrites a project it opens, so the
# copy is not the export. build_id.v, which RP6502.sv includes, is written
# by the flow's pre-flow script, run here by hand.
if(NOT (QUARTUS_MAP AND QUARTUS_SH))
    message(STATUS "No Quartus 17.0.2 - no MiSTer Quartus targets.")
    return()
endif()
set(ELAB_DIR ${CMAKE_BINARY_DIR}/elab)
add_custom_command(OUTPUT ${ELAB_DIR}.stamp
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${ELAB_DIR}
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${E} ${ELAB_DIR}
    COMMAND ${CMAKE_COMMAND} -E chdir ${ELAB_DIR}
        ${QUARTUS_SH} -t sys/build_id.tcl compile RP6502 RP6502
    COMMAND ${CMAKE_COMMAND} -E chdir ${ELAB_DIR}
        ${QUARTUS_MAP} --analysis_and_elaboration RP6502
    COMMAND ${CMAKE_COMMAND} -E touch ${ELAB_DIR}.stamp
    DEPENDS ${EXPORT_STAMP}
    COMMENT "Elaborating the MiSTer tree"
    JOB_POOL quartus
    VERBATIM)
add_custom_target(mister_elab DEPENDS ${ELAB_DIR}.stamp)

# rbf builds a copy of the export in bitstream/ that keeps its db/, with
# the stock flow's steps, as quartus_sh --flow compile runs them for
# MiSTer's maintainers: sys/build_id.tcl, its pre-flow script, then
# synthesis, the fit, the assembler and the timing analyzer, each with the
# flow's own options. They run one by one rather than as the flow so that
# the gates can count the synthesis netlist between synthesis and the
# fit, as the Pocket's do; the tree and its qsf are the same either way.
# Every file of the export is copied over the last build's, the qsf that
# Quartus rewrote among them. The gates then judge the reports. The drc
# baseline is seeded from this core's own fit; until it exists, ninja
# refuses rbf, and the build of bitstream/fit.stamp alone gives the fit to
# seed it from.
if(NOT (QUARTUS_FIT AND QUARTUS_ASM AND QUARTUS_STA AND QUARTUS_DRC))
    message(STATUS "Quartus 17.0.2 incomplete - no rbf target.")
    return()
endif()
set(BASELINE ${CMAKE_CURRENT_LIST_DIR}/quartus/drc_baseline.txt)
if(NOT EXISTS ${BASELINE})
    message(WARNING "No ${BASELINE}: rbf cannot run until it is seeded. "
        "Build bitstream/fit.stamp and seed it from "
        "bitstream/output_files/RP6502.drc.rpt.")
endif()
set(FIT_DIR ${CMAKE_BINARY_DIR}/bitstream)
file(MAKE_DIRECTORY ${FIT_DIR})
rp6502_quartus_gates(NAME "MiSTer" DIR ${FIT_DIR}
    PROJECT RP6502 TOOLS QUARTUS
    # the 5CSEBA6U23I7 has 553 M10K blocks
    MAX_M10K 553 MAX_REGISTERS 50000
    ROOT ${FIT_DIR}
    DRC_BASELINE ${BASELINE}
    SDC ${RP6502_RTL_SDC}
    COUNTS ${CMAKE_CURRENT_LIST_DIR}/quartus/sdc_counts.txt
    IGNORED ${CMAKE_CURRENT_LIST_DIR}/quartus/sys_ignored.txt
    ACCEPTED ${CMAKE_CURRENT_LIST_DIR}/quartus/sys_filters.txt
    CORNERS ${CMAKE_CURRENT_LIST_DIR}/quartus/sys_corners.txt
    MAP COMMAND ${CMAKE_COMMAND} -E copy_directory ${E} ${FIT_DIR}
        COMMAND ${QUARTUS_SH} -t sys/build_id.tcl compile RP6502 RP6502
        COMMAND ${QUARTUS_MAP} --read_settings_files=on
            --write_settings_files=off RP6502 -c RP6502
    FIT COMMAND ${QUARTUS_FIT} --read_settings_files=off
            --write_settings_files=off RP6502 -c RP6502
        COMMAND ${QUARTUS_ASM} --read_settings_files=off
            --write_settings_files=off RP6502 -c RP6502
        COMMAND ${QUARTUS_STA} RP6502 -c RP6502
    DEPENDS ${EXPORT_STAMP} ${ELAB_DIR}.stamp)
add_custom_target(rbf DEPENDS ${FIT_DIR}/signoff.stamp)

# The release: _Computer/RP6502_<date>.rbf and games/RP6502/boot.rom, the
# firmware Main loads at core start, with credits.txt beside it, as a
# MiSTer's SD card holds them, zipped, and the rbf and boot.rom in the
# tree's releases/, with the files the branch mister publishes beside the
# project, credits.txt and its license files among them.
# It runs after every export, which empties the tree.
if(NOT SW_BIN_MISTER)
    message(STATUS "No RISC-V toolchain - no boot.rom, so no package or "
        "mister target. apt install gcc-riscv64-unknown-elf")
else()
    set(PACKAGE_STAMP ${CMAKE_BINARY_DIR}/package.stamp)
    set(MISTER_BRANCH ${CMAKE_CURRENT_LIST_DIR}/release/branch)
    file(GLOB BRANCH_FILES CONFIGURE_DEPENDS ${MISTER_BRANCH}/*)
    include(${CMAKE_CURRENT_LIST_DIR}/release/licenses.cmake)
    set(license_files)
    set(pairs ${MISTER_LICENSES})
    while(pairs)
        list(POP_FRONT pairs name src)
        list(APPEND license_files ${RP6502_ROOT}/${src})
    endwhile()
    add_custom_command(OUTPUT ${PACKAGE_STAMP}
        COMMAND ${CMAKE_COMMAND} -DBUILD=${FIT_DIR} -DTREE=${E}
            -DROM=${SW_BIN_MISTER} -DPKG=${CMAKE_BINARY_DIR}/package
            -DZIP=${CMAKE_BINARY_DIR}/RP6502_MiSTer.zip
            -DBRANCH=${MISTER_BRANCH}
            -P ${CMAKE_CURRENT_LIST_DIR}/package.cmake
        COMMAND ${CMAKE_COMMAND} -E touch ${PACKAGE_STAMP}
        DEPENDS ${FIT_DIR}/signoff.stamp ${EXPORT_STAMP}
            ${SW_BIN_MISTER} ${BRANCH_FILES} ${license_files}
            ${CMAKE_CURRENT_LIST_DIR}/credits.txt
            ${CMAKE_CURRENT_LIST_DIR}/release/licenses.cmake
            ${CMAKE_CURRENT_LIST_DIR}/package.cmake
        COMMENT "Assembling the MiSTer release"
        VERBATIM)
    add_custom_target(package DEPENDS ${PACKAGE_STAMP})
    # The one target a plain build makes: the elaboration, the fit and its
    # release.
    add_custom_target(mister ALL DEPENDS ${ELAB_DIR}.stamp ${PACKAGE_STAMP})
endif()
