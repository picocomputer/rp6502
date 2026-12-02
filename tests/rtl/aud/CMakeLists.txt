set(AUD_SHIM_INCLUDES ${CMAKE_CURRENT_LIST_DIR} ${RP6502_GEN}
    ${RP6502_SRC}/host/pocket ${RP6502_SRC})

# psg.sv as wiring.sv builds it, against psg.c, and its savestate port.
rp6502_add_module_test(psg SHARDS 1 MACHINE pocket
    TOP psg
    RTL ${RP6502_ASSETS}/psg_pkg.sv ${RP6502_SRC}/core/aud/psg.sv
    SOURCES test_psg.cpp test_psg_sst.cpp psg_shim.c
        ${RP6502_SRC}/core/aud/psg.c
    INCLUDES ${AUD_SHIM_INCLUDES}
    DEFS AUD_NATIVE_RATE=48000
    DEPENDS rp6502_gen_assets rp6502_gen_c
    TIMEOUT 300)

# pcm, the OPL2's resampler and PCM on one filter, as wiring.sv has it.
set(AUD_BENCH_RTL ${RP6502_ASSETS}/rsmp_coef_pkg.sv
    ${RP6502_SRC}/core/aud/pcm.sv ${CMAKE_CURRENT_LIST_DIR}/tb_aud.sv)

# PCM against pcm.c, the OPL2's resampler against rsmp.c, and the
# savestate port of the filter and PCM.
rp6502_add_module_test(pcm_rtl SHARDS 1 MACHINE pocket
    TOP tb_aud
    RTL ${AUD_BENCH_RTL}
    SOURCES test_pcm_rtl.cpp test_rsmp_rtl.cpp test_aud_sst.cpp pcm_shim.c
        ${RP6502_SRC}/core/aud/rsmp.c
        ${RP6502_SRC}/core/sys/div64.c ${RP6502_SRC}/core/sys/ring.c
    INCLUDES ${CMAKE_CURRENT_LIST_DIR} ${RP6502_SRC} ${RP6502_GEN}
        ${RP6502_SRC}/host/pocket
    DEFS PICO_PROGRAM_NAME="RP6502-EMU" RP6502_EXFAT=0 AUD_NATIVE_RATE=48000
    DEPENDS rp6502_gen_assets rp6502_gen_c
    TIMEOUT 600)

# opl.sv against opl.c, and its savestate port. test_opl.c in the
# emulator's tree holds opl.c to the die.
set(_emu ${RP6502_ROOT}/tests/host/emu)
rp6502_add_module_test(opl SHARDS 1 MACHINE pocket
    TOP opl
    RTL ${RP6502_ASSETS}/opl_rom_pkg.sv ${RP6502_SRC}/core/aud/opl.sv
    SOURCES test_opl.cpp test_opl_sst.cpp ${RP6502_SRC}/core/aud/opl.c
        ${_emu}/opl_script.c
    INCLUDES ${RP6502_GEN} ${_emu} ${RP6502_SRC}/host/pocket
    DEPENDS rp6502_gen_assets rp6502_gen_c
    TIMEOUT 900)
