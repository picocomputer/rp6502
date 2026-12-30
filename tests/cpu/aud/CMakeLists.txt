if(RP6502_TEST_TREE STREQUAL "sokol")
    rp6502_add_test(rsmp
        SOURCES test_rsmp.c ${RP6502_SRC}/core/aud/rsmp.c
        INCLUDES ${RP6502_SRC} ${RP6502_GEN})
    add_dependencies(test_rsmp rp6502_gen_c)
    if(NOT WIN32)
        target_link_libraries(test_rsmp PRIVATE m)
    endif()

    rp6502_add_test(pcm
        SOURCES test_pcm.c ${RP6502_SRC}/core/aud/pcm.c
            ${RP6502_SRC}/core/aud/rsmp.c ${RP6502_SRC}/core/sys/div64.c
            ${RP6502_SRC}/core/sys/ring.c
        INCLUDES ${RP6502_SRC} ${RP6502_GEN} ${RP6502_SRC}/host/sokol
        DEFS PICO_PROGRAM_NAME="RP6502-EMU" RP6502_EXFAT=0)
    add_dependencies(test_pcm rp6502_gen_c)

    # At the 48 kHz the Pocket plays at, where 48000 Hz is a step of one.
    rp6502_add_test(pcm48
        SOURCES test_pcm.c ${RP6502_SRC}/core/aud/pcm.c
            ${RP6502_SRC}/core/aud/rsmp.c ${RP6502_SRC}/core/sys/div64.c
            ${RP6502_SRC}/core/sys/ring.c
        INCLUDES ${RP6502_SRC} ${RP6502_GEN} ${RP6502_SRC}/host/sokol
        DEFS PICO_PROGRAM_NAME="RP6502-EMU" RP6502_EXFAT=0
            AUD_NATIVE_RATE=48000)
    add_dependencies(test_pcm48 rp6502_gen_c)

    rp6502_add_test(psgpan
        SOURCES test_psgpan.c ${RP6502_SRC}/core/aud/psg.c
        INCLUDES ${RP6502_SRC} ${RP6502_GEN} ${RP6502_SRC}/host/sokol
        DEFS PICO_PROGRAM_NAME="RP6502-EMU" RP6502_EXFAT=0)
    add_dependencies(test_psgpan rp6502_gen_c)
endif()

if(RP6502_TEST_TREE STREQUAL "rtl" AND RP6502_SOFT_CPU)
    rp6502_add_machine_test(aud FIRMWARE MACHINE pocket JOBS 2
        LIBS rp6502_bench_sym
        DEFS AUD_ROM_PSG="${PSG_ROM}"
            AUD_ROM_OPL_EXIT="${OPL_EXIT_ROM}"
            AUD_ROM_OPL_INIT="${OPL_INIT_ROM}"
            AUD_ROM_COUNTS="${AUD_COUNTS_ROM}"
            AUD_ROM_PCM_RULES="${PCM_RULES_ROM}"
            AUD_ROM_PCM_ORDER="${PCM_ORDER_ROM}"
        DEPENDS psg_rom opl_exit_rom opl_init_rom aud_counts_rom
            pcm_rules_rom pcm_order_rom)
endif()

if(TARGET rp6502-emu)
    foreach(test psg psg_pre opl_init opl_exit bel_off pcm pcm_rules)
        rp6502_add_script_test(NAME ${test} COMMAND ${test}.asm)
    endforeach()
    rp6502_add_script_test(NAME opl_bel COMMAND opl.asm)
endif()
