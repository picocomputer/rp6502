cmake_minimum_required(VERSION 3.21)

project(rp6502-pocket NONE)

include(${CMAKE_CURRENT_LIST_DIR}/../../core/build.cmake)

include(${RP6502_ROOT}/version.cmake)

include(${CMAKE_CURRENT_LIST_DIR}/machine.cmake)
include(${RP6502_SRC}/core/rtl.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/sw.cmake)
include(${RP6502_SRC}/host/fpga/quartus.cmake)
# The core is built with Quartus 17.0.2 Lite, as the MiSTer's is, locally
# and in CI. Another Quartus is left out rather than fit with.
rp6502_quartus_tools(QUARTUS HINTS $ENV{HOME}/intelFPGA_lite/17.0/quartus/bin
    VERSION "Version 17\\.0\\.2 ")

set(POCKET_DIR ${CMAKE_BINARY_DIR}/bitstream)
set(BS_QSF ${POCKET_DIR}/rp6502.qsf)
set(APF ${RP6502_VENDOR}/openfpga/src/fpga)
rp6502_submodule(vendor/openfpga SENTINEL src/fpga/ap_core.qsf
    WANTS "the Pocket bitstream" OPTIONAL RESULT RP6502_HAVE_APF)

if(RP6502_HAVE_APF AND SW_BIN_POCKET)
    file(MAKE_DIRECTORY ${POCKET_DIR})
    # apf_constraints.sdc reads core/core_constraints.sdc by a path relative to
    # the project directory, so this core's copy is staged at that path.
    file(COPY ${RP6502_SRC}/host/pocket/quartus/core_constraints.sdc
        DESTINATION ${POCKET_DIR}/core)
    file(STRINGS ${APF}/ap_core.qsf BS_TEMPLATE)
    set(BS_LINES "")
    # The template was saved by 18.1.1, which names the timing analyzer's
    # settings TIMING_ANALYZER_. 17.0.2 knows them only as TIMEQUEST_.
    # Its synthesis and fitter effort settings are left out, so Quartus's
    # defaults apply: this core closes timing on its own logic, and the
    # template's high-performance effort and physical synthesis cost
    # minutes a fit. A path that misses at defaults gets shortened at its
    # source, not hidden by fitter effort.
    set(BS_EFFORT "OPTIMIZATION_MODE|OPTIMIZATION_TECHNIQUE|PHYSICAL_SYNTHESIS_"
        "|ADV_NETLIST_OPT_|PRE_MAPPING_RESYNTHESIS|MUX_RESTRUCTURE"
        "|ROUTER_LCELL_INSERTION|ROUTER_CLOCKING_TOPOLOGY|ECO_OPTIMIZE_TIMING"
        "|PERIPHERY_TO_CORE_PLACEMENT|FITTER_EFFORT")
    string(CONCAT BS_EFFORT ${BS_EFFORT})
    foreach(line ${BS_TEMPLATE})
        if(NOT line MATCHES "_FILE|SEARCH_PATH|SIGNALTAP|-name (${BS_EFFORT})")
            string(REPLACE "-name TIMING_ANALYZER_" "-name TIMEQUEST_"
                line "${line}")
            list(APPEND BS_LINES "${line}")
        endif()
    endforeach()
    list(APPEND BS_LINES
        "set_global_assignment -name GENERATE_RBF_FILE ON"
        "set_global_assignment -name NUM_PARALLEL_PROCESSORS ALL")
    # The SDRAM's registers are placed in the I/O elements, so the paths to
    # and from its pins are the same on every fit.
    foreach(pin dram_a dram_ba dram_dq dram_dqm dram_cke
            dram_ras_n dram_cas_n dram_we_n)
        list(APPEND BS_LINES
            "set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to ${pin}")
    endforeach()
    list(APPEND BS_LINES
        "set_instance_assignment -name FAST_INPUT_REGISTER ON -to dram_dq"
        "set_global_assignment -name SEARCH_PATH ${POCKET_DIR}"
        "set_global_assignment -name QIP_FILE ${APF}/apf/apf.qip"
        "set_global_assignment -name VERILOG_FILE ${RP6502_VENDOR}/openfpga_rp6502/core_bridge_cmd.v"
        "set_global_assignment -name VERILOG_FILE ${APF}/core/pin_ddio_clk.v"
        "set_global_assignment -name SDC_FILE ${APF}/apf/apf_constraints.sdc"
        "set_global_assignment -name SYSTEMVERILOG_FILE ${RP6502_SRC}/host/pocket/core/core_top.sv"
        "set_global_assignment -name VERILOG_FILE ${RP6502_SRC}/host/pocket/core/pocket_pll.v")
    # The machine's SDC files, after apf_constraints.sdc creates the clocks
    # and before pocket.sdc, which bounds what sync.sdc cuts.
    foreach(sdc ${RP6502_RTL_SDC})
        list(APPEND BS_LINES "set_global_assignment -name SDC_FILE ${sdc}")
    endforeach()
    list(APPEND BS_LINES
        "set_global_assignment -name SDC_FILE ${RP6502_SRC}/host/pocket/quartus/pocket.sdc"
        # Quartus finds an `include only by a search path, never in the
        # project's files, and hazard3's sources and their overrides
        # include its headers by name. The modules are all listed.
        "set_global_assignment -name SEARCH_PATH ${RP6502_VENDOR}/hazard3/hdl")
    foreach(src ${RP6502_RTL_SOURCES} ${RP6502_RTL_HAZARD3}
            ${RP6502_ASSETS}/pocket_version_pkg.sv)
        if(src MATCHES "\\.sv$")
            list(APPEND BS_LINES
                "set_global_assignment -name SYSTEMVERILOG_FILE ${src}")
        elseif(src MATCHES "\\.v$")
            list(APPEND BS_LINES
                "set_global_assignment -name VERILOG_FILE ${src}")
        else()
            continue()
        endif()
        list(APPEND BS_MACHINE_SOURCES ${src})
    endforeach()
    foreach(src pocket_sdram pocket_stage pocket_fifo pocket_word pocket_video
            pocket_i2s pocket_bridge pocket_file pocket_sst pocket_bars
            pocket_link pocket_core)
        list(APPEND BS_LINES
            "set_global_assignment -name SYSTEMVERILOG_FILE ${RP6502_POCKET_CORE}/${src}.sv")
        list(APPEND BS_POCKET_SOURCES ${RP6502_POCKET_CORE}/${src}.sv)
    endforeach()
    string(REPLACE ";" "\n" BS_QSF_TEXT "${BS_LINES}")
    file(GENERATE OUTPUT ${BS_QSF} CONTENT "${BS_QSF_TEXT}\n")
    # As generated, for fit_key, since Quartus rewrites its own.
    file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/fit.qsf
        CONTENT "${BS_QSF_TEXT}\n")
    file(WRITE ${POCKET_DIR}/rp6502.qpf "PROJECT_REVISION = \"rp6502\"\n")

    # rp6502.qsf is left out of BS_SOURCES because Quartus rewrites it during a
    # compile and the next configure writes the generated text back, so a fit
    # that depended on it would rerun after every configure that follows a
    # compile.
    set(BS_SOURCES ${BS_MACHINE_SOURCES} ${BS_POCKET_SOURCES}
        ${RP6502_SRC}/host/pocket/core/core_top.sv
        ${RP6502_SRC}/host/pocket/core/pocket_pll.v
        ${RP6502_VENDOR}/openfpga_rp6502/core_bridge_cmd.v
        ${APF}/core/pin_ddio_clk.v
        ${APF}/apf/apf_constraints.sdc
        ${APF}/ap_core.qsf
        ${RP6502_RTL_SDC}
        ${RP6502_SRC}/host/pocket/quartus/pocket.sdc
        ${RP6502_SRC}/host/pocket/quartus/core_constraints.sdc
        ${CMAKE_CURRENT_LIST_FILE}
        ${RP6502_SRC}/core/rtl.cmake
        ${RP6502_SRC}/core/gen.cmake
        ${RP6502_SRC}/host/fpga/quartus.cmake)

    # The headers and the framework's sources, which the project finds by a
    # search path and a .qip, come with their submodules and are only here.
    rp6502_quartus_fit_key(pocket DEPENDS ${BS_SOURCES}
        INPUTS ${BS_SOURCES} ${RP6502_RTL_INCLUDES} ${RP6502_RTL_HAZARD3}
            ${APF}/apf ${CMAKE_BINARY_DIR}/fit.qsf
            ${RP6502_SRC}/host/pocket/gen/rbf_r_gen.py)

    if(NOT RP6502_FITTED)
        if(NOT (QUARTUS_MAP AND QUARTUS_FIT AND QUARTUS_STA AND QUARTUS_ASM))
            message(STATUS "Quartus 17.0.2 incomplete - no pocket target.")
            return()
        endif()
        # The firmware is not in the bitstream. The host loads it into the SDRAM
        # as a data slot, so nothing here depends on it and a firmware change
        # reaches the package without a Quartus tool running.
        rp6502_quartus_gates(NAME Pocket DIR ${POCKET_DIR} PROJECT rp6502
            TOOLS QUARTUS
            # the 5CEBA4F23C8 has 308 M10K blocks
            MAX_M10K 308
            DRC_BASELINE ${RP6502_SRC}/host/pocket/quartus/drc_baseline.txt
            SDC ${RP6502_RTL_SDC} ${RP6502_SRC}/host/pocket/quartus/pocket.sdc
            COUNTS ${RP6502_SRC}/host/pocket/quartus/sdc_counts.txt
            MAP COMMAND ${QUARTUS_MAP} rp6502
            FIT COMMAND ${QUARTUS_FIT} rp6502
                COMMAND ${QUARTUS_STA} rp6502
            DEPENDS ${BS_SOURCES})

        add_custom_command(OUTPUT ${POCKET_DIR}/core.bin
            COMMAND ${QUARTUS_ASM} rp6502
            COMMAND ${RP6502_PYTHON} ${RP6502_SRC}/host/pocket/gen/rbf_r_gen.py
                ${POCKET_DIR}/output_files/rp6502.rbf
                ${POCKET_DIR}/core.bin
            WORKING_DIRECTORY ${POCKET_DIR}
            DEPENDS ${POCKET_DIR}/signoff.stamp
                ${RP6502_SRC}/host/pocket/gen/rbf_r_gen.py
            COMMENT "Assembling the Pocket bitstream"
            JOB_POOL quartus
            VERBATIM)
    endif()

    set(PKG_DIR ${CMAKE_BINARY_DIR}/package)
    set(PKG_DIST ${CMAKE_CURRENT_LIST_DIR}/dist)
    file(GLOB_RECURSE PKG_DIST_FILES ${PKG_DIST}/*)
    add_custom_command(OUTPUT ${POCKET_DIR}/package.stamp
        COMMAND ${CMAKE_COMMAND} -E rm -rf ${PKG_DIR}
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${PKG_DIST} ${PKG_DIR}
        COMMAND ${CMAKE_COMMAND}
            -DCORE_JSON=${PKG_DIR}/Cores/Rumbledethumps.RP6502/core.json
            -DSTAMP_SCRIPT=${RP6502_STAMP_SCRIPT}
            "-DSTAMP_VERSION=${RP6502_VERSION_VALUE}"
            "-DSTAMP_CI=${RP6502_CI_VALUE}"
            "-DSTAMP_GIT=${RP6502_GIT_VALUE}"
            -P ${CMAKE_CURRENT_LIST_DIR}/stamp_core_json.cmake
        COMMAND ${CMAKE_COMMAND} -E copy ${RP6502_GEN}/pocket_data.json
            ${PKG_DIR}/Cores/Rumbledethumps.RP6502/data.json
        COMMAND ${CMAKE_COMMAND} -E make_directory
            ${PKG_DIR}/Assets/rp6502/common
        COMMAND ${CMAKE_COMMAND} -E copy ${SW_BIN_POCKET}
            ${PKG_DIR}/Assets/rp6502/common/boot.bin
        COMMAND ${CMAKE_COMMAND} -E copy ${POCKET_DIR}/core.bin
            ${PKG_DIR}/Cores/Rumbledethumps.RP6502/core.bin
        COMMAND ${CMAKE_COMMAND} -E touch ${POCKET_DIR}/package.stamp
        DEPENDS ${POCKET_DIR}/core.bin ${SW_BIN_POCKET} ${PKG_DIST_FILES}
            ${RP6502_GEN}/pocket_data.json
            ${CMAKE_CURRENT_LIST_DIR}/stamp_core_json.cmake ${RP6502_STAMP_SCRIPT}
            ${CMAKE_CURRENT_LIST_DIR}/credits.txt
        COMMENT "Assembling the Pocket core package"
        VERBATIM)
    # The one Pocket target, which always ends with the package. There is no
    # target that stops after the fit or the bitstream: the fit takes about
    # seven minutes (395 s with 17.0.2 on 2026-11-28), and the sign-off, the
    # bitstream and the package after it about fifteen seconds together, so
    # stopping early saves nothing and leaves no package to load on a Pocket.
    add_custom_target(pocket ALL DEPENDS ${POCKET_DIR}/package.stamp)
elseif(NOT RP6502_HAVE_APF)
    message(STATUS "vendor/openfpga absent - no pocket target.")
elseif(NOT SW_BIN_POCKET)
    message(STATUS
        "no RISC-V toolchain - no pocket target. "
        "apt install gcc-riscv64-unknown-elf")
endif()
