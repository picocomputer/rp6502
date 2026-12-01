rp6502_add_machine_test(mtime TIMEOUT 120 MACHINE mister)

rp6502_add_machine_test(ram TIMEOUT 120 MACHINE mister)

rp6502_add_machine_test(hold TIMEOUT 600 MACHINE mister)

# cache.sv alone, in shapes of sets, ways and words a line: the Pocket's,
# the same size with four and two ways, and so few sets that nearly every
# miss replaces a line, with lines of 4, 8 and 16 words, the MiSTer's
# (cache64x8x8) among them.
foreach(_cache IN ITEMS "cache 64 8 4" "cache128x4 128 4 4"
        "cache128x2 128 2 4" "cache2x8 2 8 4" "cache4x4 4 4 4" "cache2x2 2 2 4"
        "cache64x4x8 64 4 8" "cache64x8x8 64 8 8" "cache128x8x8 128 8 8" "cache2x2x8 2 2 8"
        "cache64x4x16 64 4 16" "cache16x8x16 16 8 16"
        "cache2x4x16 2 4 16")
    separate_arguments(_cache)
    list(GET _cache 0 _name)
    list(GET _cache 1 _sets)
    list(GET _cache 2 _ways)
    list(GET _cache 3 _line)
    rp6502_add_module_test(${_name} MACHINE mister
        TOP cache
        PREFIX V${_name}
        RTL ${RP6502_SRC}/core/riscv/cache.sv
        SOURCES test_cache.cpp
        ARGS -GSETS=${_sets} -GWAYS=${_ways} -GLINE_WORDS=${_line}
            --x-initial unique
        DEFS CACHE_MODEL=V${_name} CACHE_SETS=${_sets} CACHE_WAYS=${_ways}
            CACHE_LINE=${_line}
        TIMEOUT 300)
endforeach()
