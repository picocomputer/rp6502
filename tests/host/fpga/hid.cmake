include_guard(GLOBAL)

# rp6502_fpga_hid_test(<name> SOURCES <file>... HOST <folder>)
# Adds test_<name>: a host's input glue, its <file>s, into the real HID
# drivers that every FPGA host builds, with tests/host/fpga/hid_host.c and
# the machine.h of src/host/<folder>.
#
# A host whose firmware has FatFs gives its settings in its fatfs.cmake, as
# RP6502_<HOST>_FATFS_DEFINITIONS, since its drivers.h names osal/fat.
function(rp6502_fpga_hid_test name)
    cmake_parse_arguments(H "" "HOST" "SOURCES" ${ARGN})
    string(TOUPPER ${H_HOST} _host)
    set(_fatfs RP6502_EXFAT=0)
    set(_vendor "")
    if(EXISTS ${RP6502_SRC}/host/${H_HOST}/fatfs.cmake)
        include(${RP6502_SRC}/host/${H_HOST}/fatfs.cmake)
        set(_fatfs ${RP6502_${_host}_FATFS_DEFINITIONS})
        set(_vendor ${RP6502_VENDOR})
    endif()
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
        INCLUDES ${RP6502_SRC}/host/${H_HOST} ${RP6502_SRC} ${RP6502_GEN}
            ${_vendor}
        DEFS PICO_PROGRAM_NAME="RP6502-FPGA" RP6502_LOCALE=EN ${_fatfs})
    add_dependencies(test_${name} rp6502_gen_c)
endfunction()
