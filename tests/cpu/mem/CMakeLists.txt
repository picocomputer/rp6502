rp6502_add_mut_test(rw SOURCES test_rw.cpp TIMEOUT 60
    RTL "the RW ports' step, wrap and defaults, which the fabric holds"
    RTL_MACHINE mister RTL_TIMEOUT 900)

rp6502_add_mut_test(xram SOURCES test_xram.cpp TIMEOUT 60)
