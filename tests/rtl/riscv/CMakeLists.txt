rp6502_add_machine_test(mtime TIMEOUT 120 MACHINE mister)

rp6502_add_machine_test(ram TIMEOUT 120 MACHINE mister)

rp6502_add_machine_test(hold TIMEOUT 600 MACHINE mister)

# cache.sv alone, in the two shapes that ship: the Pocket's 64 sets of 8
# ways of 4-word lines, and the MiSTer's of 8-word lines.
foreach(_cache IN ITEMS "cache 64 8 4" "cache64x8x8 64 8 8")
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
