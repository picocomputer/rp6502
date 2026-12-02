rp6502_add_mut_test(rw SOURCES test_rw.cpp
    RTL "the RW ports' step, wrap and defaults, which the fabric holds"
    RTL_MACHINE mister)

rp6502_add_mut_test(xram SOURCES test_xram.cpp)
