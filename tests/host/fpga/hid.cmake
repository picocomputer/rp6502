include_guard(GLOBAL)

# rp6502_fpga_hid_test(<name> SOURCES <file>... HOST <folder>)
# Adds test_<name>: a host's input glue, its <file>s, into the real HID
# drivers that every FPGA host builds, with tests/host/fpga/hid_host.c and
# the machine.h of src/host/<folder>. The glue reaches its registers
# through mmio.h's seam, tests/host/fpga/mmio_test.c's register file.
# The host's drivers.h names osal/fat, so the test has FatFs as every FPGA
# host's firmware has it, RP6502_OSAL_FAT_SAVE_DEFINITIONS.
function(rp6502_fpga_hid_test name)
    cmake_parse_arguments(H "" "HOST" "SOURCES" ${ARGN})
    rp6502_add_test(${name}
        SOURCES ${H_SOURCES}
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
            ${RP6502_ROOT}/tests/host/fpga/mmio_test.c
        INCLUDES ${RP6502_SRC}/host/${H_HOST} ${RP6502_SRC} ${RP6502_GEN}
            ${RP6502_VENDOR} ${RP6502_ROOT}/tests/host/fpga
        DEFS PICO_PROGRAM_NAME="RP6502-FPGA" RP6502_LOCALE=EN RP6502_MMIO_TEST=1
            ${RP6502_OSAL_FAT_SAVE_DEFINITIONS})
    add_dependencies(test_${name} rp6502_gen_c)
endfunction()
