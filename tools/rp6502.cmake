#[=======================================================================[.rst:
rp6502
------

Documentation: https://picocomputer.github.io/sdk.html

Update
^^^^^^

``cmake -P tools/rp6502.cmake`` updates the scripts in ``tools/``, the
emulator, the web player and BASIC that ``tools/`` has, and the VS Code
files. Commit the scripts; Git ignores the rest.

Commands
^^^^^^^^

* :command:`rp6502_align` checks that addresses are even.
* :command:`rp6502_argv_malloc` gives ``main()`` its arguments.
* :command:`rp6502_asm` assembles a program with RP6ASM and adds it to a ROM.
* :command:`rp6502_asset` adds a file to a ROM.
* :command:`rp6502_byproduct` adds a byproduct of the link to a ROM.
* :command:`rp6502_executable` packages the linker output as a ROM.
* :command:`rp6502_basic` packages BASIC programs as a ROM.
* :command:`rp6502_web` packages a ROM as a web page.
* :command:`rp6502_test` adds a test that runs in the emulator.

Functions named ``_rp6502_*`` are internal.

Include
^^^^^^^

``CMakeLists.txt`` includes this file before ``project()``:

.. code-block:: cmake

  cmake_minimum_required(VERSION 3.28)
  include(${CMAKE_CURRENT_LIST_DIR}/tools/rp6502.cmake)
  project(hello C ASM)

The configure preset picks the compiler: cc65 for ``CC65_TARGET_SYSTEM``,
llvm-mos for ``LLVM_MOS_PLATFORM``, or none for ``RP6502_BASIC``, a
project of BASIC programs only, and for ``RP6ASM``, a project in assembly
for RP6ASM. BASIC and RP6ASM are languages for ``project()`` in every
project. Testing is on, so no target can be named ``test``.

Tool Versions
^^^^^^^^^^^^^

``RP6502_EMU_VERSION``, ``RP6502_WEB_VERSION`` and ``RP6502_BASIC_VERSION``
pick a release, such as ``0.45``; without one, the newest in ``tools/``,
else the latest release.
``RP6502_EMU``, ``RP6502_WEB`` and ``RP6502_BASIC`` name a file to use
instead. Each comes from the cache, else the target or test property, else
the folder variable.
#]=======================================================================]

# Ubuntu 24.04 has CMake 3.28. Do not require a later version.
cmake_minimum_required(VERSION 3.28)

set(RP6502_TOOLS_REPO "picocomputer/rp6502")
set(RP6502_TOOLS_REF "main")
set(RP6502_BASIC_REPO "picocomputer/msbasic")

set(RP6502_TOOLS_DIR "${CMAKE_CURRENT_LIST_DIR}" CACHE INTERNAL "RP6502 tools directory")
get_filename_component(RP6502_PROJECT_DIR "${RP6502_TOOLS_DIR}" DIRECTORY)

# The folder of cc65-config.cmake, for find_package(cc65).
set(cc65_DIR "${RP6502_TOOLS_DIR}")

# rp6502_align(<target> <regex>)
function(rp6502_align target)
    if (NOT ARGC EQUAL 2)
        message(FATAL_ERROR "rp6502_align(<target> <regex>)")
    endif()
    get_target_property(executable_called ${target} RP6502_EXECUTABLE_CALLED)
    if (executable_called)
        message(FATAL_ERROR
            "rp6502_align(${target} ...) must be registered BEFORE calling rp6502_executable()."
        )
    endif()
    set_property(TARGET ${target} APPEND PROPERTY RP6502_ALIGN "${ARGV1}")
endfunction()

# rp6502_argv_malloc(<target>)
# main() gets argc and argv in memory from malloc()
function(rp6502_argv_malloc target)
    if (NOT ARGC EQUAL 1)
        message(FATAL_ERROR "rp6502_argv_malloc(<target>)")
    endif()
    if (NOT TARGET ${target})
        message(FATAL_ERROR "rp6502_argv_malloc(${target}): ${target} is not a target. Call add_executable(${target}) first.")
    endif()
    if (DEFINED CC65_TARGET_SYSTEM)
        target_link_options(${target} PRIVATE rp6502-argv-malloc.o)
    elseif (DEFINED LLVM_MOS_PLATFORM)
        target_link_options(${target} PRIVATE -l:rp6502-argv-malloc.o)
    else()
        message(FATAL_ERROR "rp6502_argv_malloc(${target}): BASIC has no argv.")
    endif()
endfunction()

# Migration stub: old rp6502_map() calls become rp6502_align(); the header
# is ignored.
function(rp6502_map target header regex)
    set(pattern "${regex}")
    if (ARGC EQUAL 4)
        set(pattern "(?!(?:${ARGV3})$)(?:${regex})")
    endif()
    # The escapes let the line in the warning paste into CMakeLists.txt.
    string(REPLACE "\\" "\\\\" shown "${pattern}")
    string(REPLACE "\"" "\\\"" shown "${shown}")
    message(DEPRECATION
        "rp6502_map(${target} ${header} ...): change it to rp6502_align(${target} \"${shown}\").")
    rp6502_align(${target} "${pattern}")
endfunction()

# rp6502_asset(<target> <address> | RAM(<x>) | XRAM(<x>) <file>)
# With rp6502_basic(), <x> must be a number: a BASIC ROM has no ELF file.
function(rp6502_asset target)
    _rp6502_same_folder(${target} "rp6502_asset(${target})")
    get_target_property(executable_called ${target} RP6502_EXECUTABLE_CALLED)
    if (executable_called)
        message(FATAL_ERROR
            "rp6502_asset(${target} ...) must be registered BEFORE calling rp6502_executable() or rp6502_basic()."
        )
    endif()
    # CMake passes RAM(<x>) as the four arguments RAM, (, <x> and ).
    set(args ${ARGN})
    list(LENGTH args argc)
    list(GET args 0 addr)
    set(sym FALSE)
    if (addr STREQUAL "RAM" OR addr STREQUAL "XRAM")
        if (NOT argc EQUAL 5)
            message(FATAL_ERROR "rp6502_asset(${target} ${addr}(<address>) <in_file>)")
        endif()
        list(GET args 1 opened)
        list(GET args 2 token)
        list(GET args 3 closed)
        if (NOT opened STREQUAL "(" OR NOT closed STREQUAL ")")
            message(FATAL_ERROR "rp6502_asset(${target} ${addr}(<address>) <in_file>)")
        endif()
        # <x> may name a symbol of the program.
        set(addr "${addr}(${token})")
        set(sym TRUE)
        list(GET args 4 in_file)
    else()
        if (NOT argc EQUAL 2)
            message(FATAL_ERROR "rp6502_asset(<target> <address> <file>)")
        endif()
        list(GET args 1 in_file)
    endif()
    get_filename_component(src_file "${in_file}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    file(RELATIVE_PATH rel_path "${CMAKE_SOURCE_DIR}" "${src_file}")
    if (IS_ABSOLUTE "${rel_path}" OR rel_path MATCHES "^\\.\\.")
        get_filename_component(rel_path "${src_file}" NAME)
    endif()
    string(MAKE_C_IDENTIFIER "${addr}" key)
    set(out_file "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${target}.rp6502/${key}/${rel_path}")
    get_filename_component(out_dir "${out_file}" DIRECTORY)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(create
        COMMAND "${Python3_EXECUTABLE}"
                "${RP6502_TOOLS_DIR}/rp6502.py"
                create
                -a "${addr}"
                -o "${out_file}"
                "${src_file}")
    if (sym)
        list(APPEND create --elf "$<TARGET_PROPERTY:${target},RP6502_ELF>")
    endif()
    set(create COMMAND ${CMAKE_COMMAND} -E make_directory "${out_dir}" ${create})
    add_custom_command(
        OUTPUT "${out_file}"
        DEPENDS "${src_file}" "${RP6502_TOOLS_DIR}/rp6502.py"
        ${create}
        VERBATIM
    )
    # Never compile the asset, whatever its extension.
    set_source_files_properties("${out_file}" PROPERTIES HEADER_FILE_ONLY TRUE)
    _rp6502_add_rom(${target} "${src_file}" "${out_file}")
    set_target_properties(${target} PROPERTIES
        RP6502_ASSET_CMD_${index} "${create}")
    if (sym)
        set_property(TARGET ${target} PROPERTY RP6502_ASSET_SYM_${index} TRUE)
    endif()
    set_property(TARGET ${target} APPEND PROPERTY RP6502_ASSET_NAMES "${addr}")
endfunction()

# rp6502_asm(<target> <source> [<name>=<value>...])
# Assembles <source> with rp6asm.py into <build>/<target>/asm/, once for each
# call, and adds what it makes, memory and assets, to the ROM. The values
# replace constants of the source and name the files: hello-LEVEL-2.rp6502, its
# ELF file .elf and its listing .lst. The include folders and compile definitions
# of <target> count too, and OBJECT_DEPENDS of <source>.
function(rp6502_asm target source)
    _rp6502_same_folder(${target} "rp6502_asm(${target})")
    get_target_property(executable_called ${target} RP6502_EXECUTABLE_CALLED)
    if (executable_called)
        message(FATAL_ERROR
            "rp6502_asm(${target} ...) must be registered BEFORE calling rp6502_executable()."
        )
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    get_filename_component(path "${source}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    get_filename_component(name "${source}" NAME_WE)
    set(defines)
    foreach(define IN LISTS ARGN)
        list(APPEND defines -D "${define}")
        string(REGEX REPLACE "[^A-Za-z0-9_]+" "-" define "${define}")
        string(APPEND name "-${define}")
    endforeach()
    get_source_file_property(depends "${path}" OBJECT_DEPENDS)
    if (NOT depends)
        set(depends)
    endif()
    set(out "${CMAKE_CURRENT_BINARY_DIR}/${target}/asm/${name}")
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${target}/asm")
    set(folders "$<TARGET_PROPERTY:${target},INCLUDE_DIRECTORIES>")
    set(constants "$<TARGET_PROPERTY:${target},COMPILE_DEFINITIONS>")
    add_custom_command(
        OUTPUT "${out}.rp6502"
        BYPRODUCTS "${out}.elf" "${out}.lst"
        COMMAND "${Python3_EXECUTABLE}" "${RP6502_TOOLS_DIR}/rp6asm.py"
            "${path}" -o "${out}.rp6502" -l --depfile "${out}.d"
            "$<$<BOOL:${folders}>:-I;$<JOIN:${folders},;-I;>>"
            "$<$<BOOL:${constants}>:-D;$<JOIN:${constants},;-D;>>"
            ${defines}
        DEPENDS "${path}" ${depends}
            "${RP6502_TOOLS_DIR}/rp6asm.py" "${RP6502_TOOLS_DIR}/rp6502.py"
        DEPFILE "${out}.d"
        # From the project's directory, so the ELF file names the sources from
        # there, and they are found when the project is somewhere else.
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        COMMENT "Assembling ${name}"
        COMMAND_EXPAND_LISTS
        VERBATIM
    )
    set_source_files_properties("${out}.rp6502" PROPERTIES HEADER_FILE_ONLY TRUE)
    _rp6502_add_rom(${target} "${path}" "${out}.rp6502")
    set_property(TARGET ${target} APPEND PROPERTY RP6502_ASM_ELFS "${out}.elf")
endfunction()

# rp6502_executable(<target> [DATA <addr>] [NMI <addr>] [RESET <addr>]
#                   [IRQ <addr>] [<rom>...])
# <addr> is a number, "file" or "default".
function(rp6502_executable target)
    _rp6502_same_folder(${target} "rp6502_executable(${target})")
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "DATA;RESET;IRQ;NMI" "")
    if (arg_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR
            "rp6502_executable(${target} ...): ${arg_KEYWORDS_MISSING_VALUES} needs an address.")
    endif()
    # DEFINED, not truthy: an address of 0 is valid.
    foreach(key DATA RESET IRQ NMI)
        string(TOLOWER "${key}_addr" var)
        if (DEFINED arg_${key})
            set(${var} "${arg_${key}}")
        else()
            set(${var} "none")
        endif()
    endforeach()
    set(extra_roms ${arg_UNPARSED_ARGUMENTS})
    _rp6502_default_address(default_addr)
    foreach(V data_addr nmi_addr reset_addr irq_addr)
        if (${V} STREQUAL "default")
            set(${V} "${default_addr}")
        endif()
    endforeach()
    set(all_extra_roms)
    foreach(rom IN LISTS extra_roms)
        if (IS_ABSOLUTE "${rom}")
            list(APPEND all_extra_roms "${rom}")
        else()
            list(APPEND all_extra_roms "${CMAKE_CURRENT_SOURCE_DIR}/${rom}")
        endif()
    endforeach()
    # With no source to compile, nothing is linked: the ROMs are the program.
    get_target_property(sources ${target} SOURCES)
    set(linked_program TRUE)
    if (CMAKE_RP6ASM_COMPILER_LOADED AND NOT sources)
        set(linked_program FALSE)
        set_target_properties(${target} PROPERTIES LINKER_LANGUAGE RP6ASM SUFFIX "")
    endif()
    # Link byproducts and RAM()/XRAM() assets are made after the link,
    # since they need the link output or its symbols.
    get_target_property(asset_roms ${target} RP6502_ASSET_ROMS)
    get_target_property(byproducts ${target} RP6502_BYPRODUCTS)
    set(pre_link)
    set(post_link)
    set(post_link_roms)
    set(sym_sources)
    if (asset_roms)
        list(APPEND all_extra_roms ${asset_roms})
        set(index 0)
        foreach(rom IN LISTS asset_roms)
            get_target_property(src ${target} RP6502_ASSET_SRC_${index})
            get_target_property(sym ${target} RP6502_ASSET_SYM_${index})
            get_target_property(cmd ${target} RP6502_ASSET_CMD_${index})
            if (byproducts AND src IN_LIST byproducts)
                list(APPEND post_link ${cmd})
                list(APPEND post_link_roms "${rom}")
            elseif (sym)
                list(APPEND post_link ${cmd})
                list(APPEND post_link_roms "${rom}")
                list(APPEND sym_sources "${src}")
            else()
                list(APPEND pre_link "${rom}")
            endif()
            math(EXPR index "${index} + 1")
        endforeach()
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    _rp6502_target_folder(${target} folder)
    set(rom_file "${folder}/${target}.rp6502")
    set(tool_command "${Python3_EXECUTABLE}"
        "${RP6502_TOOLS_DIR}/rp6502.py"
        create
    )
    set(executable_inputs)
    if (NOT data_addr STREQUAL "none")
        list(APPEND tool_command -a "${data_addr}")
        list(APPEND executable_inputs "$<TARGET_FILE:${target}>")
    endif ()
    if (NOT nmi_addr STREQUAL "none")
        list(APPEND tool_command -n "${nmi_addr}")
    endif ()
    if (NOT reset_addr STREQUAL "none")
        list(APPEND tool_command -r "${reset_addr}")
    endif ()
    if (NOT irq_addr STREQUAL "none")
        list(APPEND tool_command -i "${irq_addr}")
    endif ()
    list(APPEND tool_command
        -o "${rom_file}"
        ${executable_inputs}
        -- ${all_extra_roms}
    )
    # As sources, assets build before the link and relink on change.
    if (pre_link)
        target_sources(${target} PRIVATE ${pre_link})
    endif()
    # Sources of assets whose address is a symbol: dependencies only, never compiled.
    if (sym_sources)
        set_source_files_properties(${sym_sources} PROPERTIES HEADER_FILE_ONLY TRUE)
        target_sources(${target} PRIVATE ${sym_sources})
    endif()
    if (post_link_roms)
        list(REMOVE_ITEM all_extra_roms ${post_link_roms})
    endif()
    # rp6502.py too, so a tools update remakes the ROM.
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS
        ${all_extra_roms} ${sym_sources} "${RP6502_TOOLS_DIR}/rp6502.py")
    # Write the ELF first; rp6502.py reads some asset addresses from it.
    set(elf_file "${folder}/${target}.elf")
    if (CMAKE_C_COMPILER_ID STREQUAL "cc65")
        set(linked "$<TARGET_FILE:${target}>.dbg")
    else()
        set(linked "$<TARGET_FILE:${target}>.elf")
        # In a Release too: the sizes of the variables are in what -g writes,
        # and it changes no code.
        target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:-g>)
    endif()
    get_property(aligns TARGET ${target} PROPERTY RP6502_ALIGN)
    set(align_args)
    foreach(regex IN LISTS aligns)
        list(APPEND align_args --align "${regex}")
    endforeach()
    set(elf_command
        COMMAND "${Python3_EXECUTABLE}" "${RP6502_TOOLS_DIR}/rp6502.py"
                elf -o "${elf_file}" "${linked}"
                --commands "${CMAKE_BINARY_DIR}/compile_commands.json"
                --objects "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${target}.dir"
                --work "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${target}.work"
                --root "${CMAKE_SOURCE_DIR}"
                ${align_args})
    if (NOT linked_program)
        # A ROM of one program has its ELF file beside it, for the debugger, the
        # scripts and the tests. Of several, each stays in asm/.
        get_target_property(asm_elfs ${target} RP6502_ASM_ELFS)
        list(LENGTH asm_elfs count)
        if (asm_elfs AND count EQUAL 1)
            set(elf_command COMMAND ${CMAKE_COMMAND} -E copy "${asm_elfs}" "${elf_file}")
        else()
            set(elf_command)
            set(elf_file)
        endif()
    endif()
    add_custom_command(TARGET ${target} POST_BUILD
        ${elf_command}
        ${post_link}
        COMMAND ${CMAKE_COMMAND} -E rm -f "${rom_file}"
        COMMAND ${tool_command}
        BYPRODUCTS "${rom_file}" ${elf_file} ${post_link_roms}
        VERBATIM
    )
    # rp6502.py elf reads the compile commands of the target.
    set_target_properties(${target} PROPERTIES
        EXPORT_COMPILE_COMMANDS ON
        RP6502_EXECUTABLE_CALLED TRUE
        RP6502_ROM "${rom_file}"
        RP6502_ELF "${elf_file}")
endfunction()

# rp6502_basic(<target> [<autorun>])
# Call after the rp6502_asset() calls that add the programs.
function(rp6502_basic target)
    set(caller "rp6502_basic(${target})")
    if (ARGC GREATER 2 OR NOT TARGET ${target})
        message(FATAL_ERROR
            "rp6502_basic(<target> [<autorun>]), after add_executable(<target>) "
            "and its rp6502_asset() calls")
    endif()
    if (NOT CMAKE_BASIC_COMPILER_LOADED)
        message(FATAL_ERROR
            "${caller}: BASIC is not a language of the project. List it in "
            "project(), as in project(<name> BASIC) or project(<name> C ASM BASIC).")
    endif()
    if (ARGC EQUAL 2)
        set(dir "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${target}.basic")
        # The ROM: drive ignores case, and BASIC is written in capitals.
        string(TOUPPER "${ARGV1}" autorun)
        get_target_property(names ${target} RP6502_ASSET_NAMES)
        string(TOUPPER "${names}" names)
        if (NOT autorun IN_LIST names)
            message(FATAL_ERROR
                "${caller}: no rp6502_asset(${target} ${ARGV1} ...) comes before it.")
        endif()
        # file(CONFIGURE) keeps the ROM from rebuilding at every configure.
        file(CONFIGURE OUTPUT "${dir}/autorun.bas" CONTENT "10 RUN \"ROM:${autorun}\"\n")
        rp6502_asset(${target} autorun.bas "${dir}/autorun.bas")
    endif()
    get_target_property(assets ${target} RP6502_ASSET_ROMS)
    if (NOT assets)
        set(assets)
    endif()
    # As sources, the assets are built before the link that merges them.
    target_sources(${target} PRIVATE ${assets})
    _rp6502_target_folder(${target} folder)
    set(rom "${folder}/${target}.rp6502")
    set_target_properties(${target} PROPERTIES LINKER_LANGUAGE BASIC SUFFIX "")
    # The link writes the ROM; Ninja needs a rule that declares it.
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E true
        BYPRODUCTS "${rom}"
        VERBATIM)
    # BASIC is added at the end of configure; its version can be set later.
    set_target_properties(${target} PROPERTIES
        RP6502_EXECUTABLE_CALLED TRUE
        RP6502_BASIC_TARGET TRUE
        RP6502_ROM "${rom}")
endfunction()

# rp6502_web(<target> [OUTPUT <name>.zip] [PAGE <file> | <folder>]
#            [CONFIG <text>])
# Call after rp6502_executable() or rp6502_basic().
function(rp6502_web target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "OUTPUT;PAGE;CONFIG" "")
    set(caller "rp6502_web(${target})")
    if (arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR
            "${caller}: ${arg_UNPARSED_ARGUMENTS} follows no keyword. rp6502_web(<target> "
            "[OUTPUT <name>.zip] [PAGE <file> | <folder>] [CONFIG <text>])")
    endif()
    if (arg_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR "${caller}: ${arg_KEYWORDS_MISSING_VALUES} needs a value.")
    endif()
    set(rom_file "")
    if (TARGET ${target})
        get_target_property(rom_file ${target} RP6502_ROM)
    endif()
    if (NOT rom_file)
        message(FATAL_ERROR
            "${caller}: ${target} makes no ROM. Call rp6502_executable(${target} ...) "
            "or rp6502_basic(${target} ...) before rp6502_web(${target} ...).")
    endif()
    set(zip "${target}.zip")
    if (arg_OUTPUT)
        set(zip "${arg_OUTPUT}")
    endif()
    if (NOT zip MATCHES "^[A-Za-z0-9_-][A-Za-z0-9._-]*\\.zip$")
        message(FATAL_ERROR "${caller}: OUTPUT ${zip} is not a file name ending in .zip.")
    endif()
    string(REGEX REPLACE "\\.zip$" "" name "${zip}")
    get_property(zips GLOBAL PROPERTY RP6502_WEB_ZIPS)
    if (zip IN_LIST zips)
        message(FATAL_ERROR "${caller}: two rp6502_web() calls make ${zip}.")
    endif()
    set_property(GLOBAL APPEND PROPERTY RP6502_WEB_ZIPS "${zip}")
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${name}.web")

    # An empty page is the index.html of the web player.
    set(page)
    set(folder)
    if (arg_PAGE)
        get_filename_component(path "${arg_PAGE}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        if (IS_DIRECTORY "${path}")
            set(folder "${path}")
            if (EXISTS "${path}/index.html")
                set(page "${path}/index.html")
            endif()
        elseif (EXISTS "${path}")
            set(page "${path}")
        else()
            message(FATAL_ERROR "${caller}: PAGE ${arg_PAGE} is not a file or a folder.")
        endif()
    endif()
    set(folder_files)
    set(folder_entries)
    if (folder)
        file(GLOB_RECURSE found LIST_DIRECTORIES false CONFIGURE_DEPENDS "${folder}/*")
        foreach(file IN LISTS found)
            file(RELATIVE_PATH relative "${folder}" "${file}")
            if (relative STREQUAL "${target}.rp6502" OR relative STREQUAL "rp6502.js"
                    OR relative STREQUAL "rp6502.wasm")
                message(FATAL_ERROR "${caller}: ${arg_PAGE}/${relative} has the name of a file rp6502_web() makes.")
            endif()
            list(APPEND folder_files "${file}")
        endforeach()
        file(GLOB folder_entries LIST_DIRECTORIES true RELATIVE "${folder}" "${folder}/*")
        list(REMOVE_ITEM folder_entries index.html)
    endif()
    if (page)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${page}")
    endif()

    set(merge)
    if (NOT page)
        string(APPEND merge ", {title: ''}")
    endif()
    execute_process(COMMAND git -C "${CMAKE_SOURCE_DIR}" remote get-url origin
        OUTPUT_VARIABLE origin OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if (origin MATCHES "github\\.com[:/]([^/]+/[^/]+)$")
        string(REGEX REPLACE "\\.git$" "" repo "${CMAKE_MATCH_1}")
        string(APPEND merge ", {github: '${repo}'}")
    endif()
    # Object.assign() keeps the last value of a key, so CONFIG goes last.
    set(config)
    set(options "options")
    if (DEFINED arg_CONFIG)
        # Migration: accept run, the old name of autoplay.
        set(key "(^|[^A-Za-z0-9_$])")
        set(run "${key}run[ \t\r\n]*:[ \t\r\n]*['\"]([A-Za-z]*)['\"]")
        if (arg_CONFIG MATCHES "${run}")
            set(old "${CMAKE_MATCH_2}")
            set(value "${old}")
            if (arg_CONFIG MATCHES "${key}autoplay[ \t\r\n]*:")
                message(FATAL_ERROR "${caller}: CONFIG sets both run and autoplay.")
            elseif (value STREQUAL "always")
                set(value on)
            elseif (value STREQUAL "onaudio")
                set(value auto)
            elseif (value STREQUAL "onclick")
                set(value off)
            else()
                message(FATAL_ERROR "${caller}: run in CONFIG must be always, onaudio or onclick.")
            endif()
            message(WARNING "${caller}: in CONFIG, change run: '${old}' to autoplay: '${value}'.")
            string(REGEX REPLACE "${run}" "\\1autoplay: '${value}'" arg_CONFIG "${arg_CONFIG}")
        endif()
        set(config "    const config = {\n${arg_CONFIG}\n};\n")
        set(options "Object.assign(options, config)")
    endif()
    # Inserted after the rp6502.js tag, so it wraps rp6502() before any call.
    string(CONCAT script
        "\n<script>\n"
        "// rp6502_web()\n"
        "rp6502 = ((call) => (container, page_rom, options) => {\n"
        "    const rom = '${target}.rp6502';\n"
        "    options = Object.assign({}, options${merge});\n"
        "${config}"
        "    return call(container, rom, ${options});\n"
        "})(rp6502);\n"
        "</script>")
    # The page is written at the end of configure, when the web version is
    # final.
    set_property(GLOBAL PROPERTY RP6502_WEB_TARGET_${name} "${target}")
    set_property(GLOBAL PROPERTY RP6502_WEB_DIR_${name} "${dir}")
    set_property(GLOBAL PROPERTY RP6502_WEB_PAGE_${name} "${page}")
    set_property(GLOBAL PROPERTY RP6502_WEB_SCRIPT_${name} "${script}")
    set_property(GLOBAL PROPERTY RP6502_WEB_FILES_${name} "${folder_files}")
    set(out "${CMAKE_BINARY_DIR}/web")

    set(stage "${out}/${name}")
    set(copy_folder)
    if (folder)
        set(copy_folder COMMAND "${CMAKE_COMMAND}" -E copy_directory "${folder}" "${stage}")
    endif()
    # The zip is a POST_BUILD step; page or player changes relink the target.
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS
        "${dir}/index.html" "${dir}/sources.txt" ${folder_files})
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${stage}" "${out}/${zip}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${stage}"
        ${copy_folder}
        COMMAND "${CMAKE_COMMAND}" -E copy
            "${dir}/emulator/rp6502.js" "${dir}/emulator/rp6502.wasm" "${dir}/index.html"
            "${stage}"
        COMMAND "${CMAKE_COMMAND}" -E copy "${rom_file}" "${stage}/${target}.rp6502"
        COMMAND "${CMAKE_COMMAND}" -E chdir "${stage}"
            "${CMAKE_COMMAND}" -E tar cf "${out}/${zip}" --format=zip --
            index.html rp6502.js rp6502.wasm ${target}.rp6502 ${folder_entries}
        BYPRODUCTS "${out}/${zip}"
        COMMENT "Packaging web/${zip}"
        VERBATIM
    )
endfunction()

# rp6502_test(NAME <name> [TARGET <target>] COMMAND <file> [<arg>...])
# The project is built first, or only <target>, which can be EXCLUDE_FROM_ALL.
# <file> is a Python test, an .asm with def test_...() in it, or a script.
function(rp6502_test)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "NAME;TARGET" "COMMAND")
    if (NOT DEFINED arg_NAME OR NOT DEFINED arg_COMMAND OR arg_UNPARSED_ARGUMENTS
            OR arg_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR "rp6502_test(NAME <name> [TARGET <target>] COMMAND <file> [<arg>...])")
    endif()
    set(name "${arg_NAME}")
    set(caller "rp6502_test(NAME ${name})")
    set(args "${arg_COMMAND}")
    list(POP_FRONT args file)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    get_filename_component(path "${file}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    if (NOT EXISTS "${path}")
        message(FATAL_ERROR "${caller}: ${file} is not a file.")
    endif()
    # CMake refuses a repeated test name only inside one folder.
    get_property(names GLOBAL PROPERTY RP6502_TESTS)
    if (name IN_LIST names)
        message(FATAL_ERROR "${caller}: the project already has a test named ${name}.")
    endif()
    set_property(GLOBAL APPEND PROPERTY RP6502_TESTS "${name}")
    # The emulator is linked at the end of configure, by this folder's
    # settings.
    set_property(GLOBAL PROPERTY RP6502_TEST_DIR_${name} "${CMAKE_CURRENT_SOURCE_DIR}")
    # ctest does not make the working folder.
    set(dir "${CMAKE_BINARY_DIR}/test/${name}")
    file(MAKE_DIRECTORY "${dir}")
    set(emu "${dir}/${RP6502_EMU_NAME}")
    # The test runs under the lock of its folder, with save.sav removed first.
    set(run "${CMAKE_COMMAND}" -P "${RP6502_TOOLS_DIR}/rp6502.cmake" -- test "${dir}")
    if (path MATCHES "\\.py$")
        add_test(NAME ${name}
            COMMAND ${run} "${Python3_EXECUTABLE}" "${path}" --save-file "${dir}/save.sav" ${args}
            WORKING_DIRECTORY "${dir}")
        set_tests_properties(${name} PROPERTIES ENVIRONMENT
            "PYTHONPATH=${RP6502_TOOLS_DIR};PYTHONDONTWRITEBYTECODE=1;RP6502_EMU=${emu}")
    elseif (path MATCHES "\\.asm$")
        add_test(NAME ${name}
            COMMAND ${run} "${Python3_EXECUTABLE}" "${RP6502_TOOLS_DIR}/rp6asm.py" "${path}"
                --test --save-file "${dir}/save.sav" ${args}
            WORKING_DIRECTORY "${dir}")
        set_tests_properties(${name} PROPERTIES ENVIRONMENT
            "PYTHONDONTWRITEBYTECODE=1;RP6502_EMU=${emu}")
    else()
        add_test(NAME ${name}
            COMMAND ${run} "${emu}" --save-file "${dir}/save.sav" --script "${path}" ${args}
            WORKING_DIRECTORY "${dir}")
    endif()
    set(build rp6502.build)
    if (DEFINED arg_TARGET)
        set(build rp6502.build.${arg_TARGET})
        set_property(GLOBAL APPEND PROPERTY RP6502_TEST_TARGETS ${arg_TARGET})
    else()
        set_property(GLOBAL PROPERTY RP6502_TEST_ALL TRUE)
    endif()
    set_tests_properties(${name} PROPERTIES FIXTURES_REQUIRED ${build})
endfunction()

# rp6502_byproduct(<target> <address> | RAM(<x>) | XRAM(<x>) <file>)
# Call before rp6502_executable().
function(rp6502_byproduct target)
    set(args ${ARGN})
    list(LENGTH args argc)
    if (NOT argc EQUAL 2 AND NOT argc EQUAL 5)
        message(FATAL_ERROR "rp6502_byproduct(<target> <address> <file>)")
    endif()
    list(POP_BACK args file)
    get_filename_component(file "${file}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}/${target}")
    set_property(TARGET ${target} APPEND PROPERTY RP6502_BYPRODUCTS "${file}")
    rp6502_asset(${target} ${args} "${file}")
endfunction()

# Internal helpers of the commands above

# Custom commands and source file properties reach only same-folder targets.
function(_rp6502_same_folder target caller)
    if (NOT TARGET ${target})
        message(FATAL_ERROR "${caller}: ${target} is not a target. Call add_executable(${target}) first.")
    endif()
    get_target_property(dir ${target} SOURCE_DIR)
    if (NOT dir STREQUAL CMAKE_CURRENT_SOURCE_DIR)
        message(FATAL_ERROR
            "${caller}: call it in ${dir}/CMakeLists.txt, where add_executable(${target}) is.")
    endif()
endfunction()

# Adds <rom>, made from <src>, to what rp6502_executable() merges, and sets
# index to its place there.
function(_rp6502_add_rom target src rom)
    get_target_property(roms ${target} RP6502_ASSET_ROMS)
    list(LENGTH roms index)
    if (NOT roms)
        set(index 0)
    endif()
    set_property(TARGET ${target} PROPERTY RP6502_ASSET_SRC_${index} "${src}")
    set_property(TARGET ${target} APPEND PROPERTY RP6502_ASSET_ROMS "${rom}")
    set(index ${index} PARENT_SCOPE)
endfunction()

# cc65 links at a fixed address; llvm-mos writes the address into the file.
function(_rp6502_default_address var)
    if(CMAKE_C_COMPILER_ID STREQUAL "cc65")
        set(${var} 0x200 PARENT_SCOPE)
    else()
        set(${var} file PARENT_SCOPE)
    endif()
endfunction()

# Sets <out_var> to <build>/<target>/; removes a file there left by older tools.
function(_rp6502_target_folder target out_var)
    set(folder "${CMAKE_CURRENT_BINARY_DIR}/${target}")
    if(EXISTS "${folder}" AND NOT IS_DIRECTORY "${folder}")
        file(REMOVE "${folder}")
    endif()
    file(MAKE_DIRECTORY "${folder}")
    set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${folder}")
    set_property(GLOBAL APPEND PROPERTY RP6502_TARGETS ${target})
    set(${out_var} "${folder}" PARENT_SCOPE)
endfunction()

# Cache, else property, else variable. With FILE, a boolean counts as unset.
function(_rp6502_setting name want kind item dir out_var)
    set(cache)
    if(DEFINED CACHE{${name}})
        set(cache "$CACHE{${name}}")
    endif()
    if(kind STREQUAL "TARGET")
        get_target_property(property ${item} ${name})
    else()
        get_test_property(${item} ${name} DIRECTORY "${dir}" property)
    endif()
    get_directory_property(variable DIRECTORY "${dir}" DEFINITION ${name})
    foreach(level cache property variable)
        set(value "${${level}}")
        if(value STREQUAL "" OR value MATCHES "NOTFOUND$")
            continue()
        endif()
        string(TOUPPER "${value}" upper)
        if(want STREQUAL "FILE" AND upper MATCHES "^(1|0|ON|OFF|YES|NO|TRUE|FALSE|Y|N|IGNORE)$")
            continue()
        endif()
        set(${out_var} "${value}" PARENT_SCOPE)
        return()
    endforeach()
    set(${out_var} "" PARENT_SCOPE)
endfunction()

# <tool> is EMU, WEB or BASIC. EMU's file is empty when the host has no
# emulator.
function(_rp6502_resolve tool kind item dir file_var source_var)
    _rp6502_setting(RP6502_${tool} FILE ${kind} ${item} "${dir}" file)
    if(NOT file STREQUAL "")
        get_filename_component(file "${file}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
        if(NOT EXISTS "${file}" OR IS_DIRECTORY "${file}")
            message(FATAL_ERROR "RP6502_${tool} ${file} is not a file.")
        endif()
        # A rebuilt file replaces the links to it at the next configure.
        set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${file}")
        set(${file_var} "${file}" PARENT_SCOPE)
        set(${source_var} "file ${file}" PARENT_SCOPE)
        return()
    endif()
    _rp6502_setting(RP6502_${tool}_VERSION VERSION ${kind} ${item} "${dir}" version)
    if(NOT version STREQUAL "" AND NOT version MATCHES "^[0-9][0-9A-Za-z.+_-]*$")
        message(FATAL_ERROR "RP6502_${tool}_VERSION ${version}: a version starts with a digit, such as 0.40.")
    endif()
    # Every target and test with the same version gets the same file.
    set(key "RP6502_RESOLVED_${tool}_${version}")
    get_property(done GLOBAL PROPERTY ${key} SET)
    if(NOT done)
        _rp6502_release(${tool} "${version}" file version repo)
        if(tool STREQUAL "BASIC")
            _rp6502_unpack("${file}" folder)
            set(file "${folder}/basic.rp6502")
            if(NOT EXISTS "${file}")
                message(FATAL_ERROR "msbasic-${version}.zip has no basic.rp6502.")
            endif()
        elseif(tool STREQUAL "EMU" AND NOT file STREQUAL "")
            _rp6502_unpack("${file}" folder)
            set(file "${folder}/${RP6502_HOST_MEMBER}")
            if(NOT EXISTS "${file}")
                message(FATAL_ERROR "${folder} has no ${RP6502_HOST_MEMBER}.")
            endif()
            if(NOT CMAKE_HOST_WIN32)
                file(CHMOD "${file}" PERMISSIONS
                    OWNER_READ OWNER_WRITE OWNER_EXECUTE
                    GROUP_READ GROUP_EXECUTE
                    WORLD_READ WORLD_EXECUTE)
            endif()
        endif()
        set_property(GLOBAL PROPERTY ${key} "${file}" "release ${repo} v${version}")
    endif()
    get_property(done GLOBAL PROPERTY ${key})
    list(GET done 0 file)
    list(GET done 1 source)
    set(${file_var} "${file}" PARENT_SCOPE)
    set(${source_var} "${source}" PARENT_SCOPE)
endfunction()

# An empty <version> is the newest in tools/, else the latest release.
function(_rp6502_release tool version file_var version_var repo_var)
    if(tool STREQUAL "BASIC")
        set(repo "${RP6502_BASIC_REPO}")
        set(name "msbasic-@.zip")
        set(versions "^msbasic-(.+)\\.zip$")
    else()
        set(repo "${RP6502_TOOLS_REPO}")
        set(versions "^rp6502-(.+)-web\\.zip$")
        if(tool STREQUAL "WEB")
            set(name "rp6502-@-web.zip")
        else()
            # In this host's order of preference.
            set(name)
            foreach(suffix IN LISTS RP6502_HOST_SUFFIX)
                list(APPEND name "rp6502-@-${suffix}")
            endforeach()
        endif()
    endif()
    set(required TRUE)
    if(tool STREQUAL "EMU")
        set(required FALSE)
        if(NOT RP6502_HOST_SUFFIX)
            message(NOTICE "No emulator: no release has one for this host.")
            set(${file_var} "" PARENT_SCOPE)
            set(${version_var} "" PARENT_SCOPE)
            set(${repo_var} "${repo}" PARENT_SCOPE)
            return()
        endif()
    endif()
    # .unsupported counts only when no working file exists.
    foreach(ending IN ITEMS "" "(\\.unsupported)")
        if(version STREQUAL "")
            foreach(each IN LISTS name)
                string(REPLACE "." "\\." pattern "${each}")
                string(REPLACE "@" "(.+)" pattern "^${pattern}${ending}$")
                _rp6502_newest("${pattern}" newest)
                if(version STREQUAL "" OR newest VERSION_GREATER version)
                    set(version "${newest}")
                endif()
            endforeach()
        endif()
    endforeach()
    if(version STREQUAL "")
        _rp6502_latest("${repo}" "${versions}" ${required} version)
    endif()
    set(file "")
    if(NOT version STREQUAL "")
        string(REPLACE "@" "${version}" name "${name}")
        _rp6502_fetch_release("${repo}" "${version}" "${name}" ${required} file)
    endif()
    set(${file_var} "${file}" PARENT_SCOPE)
    set(${version_var} "${version}" PARENT_SCOPE)
    set(${repo_var} "${repo}" PARENT_SCOPE)
endfunction()

# Newest version in tools/ matching <regex> (group 1 is the version), or "".
function(_rp6502_newest regex out_var)
    file(GLOB names RELATIVE "${RP6502_TOOLS_DIR}" "${RP6502_TOOLS_DIR}/*")
    set(newest "")
    foreach(name IN LISTS names)
        if(name MATCHES "${regex}")
            if(newest STREQUAL "" OR CMAKE_MATCH_1 VERSION_GREATER newest)
                set(newest "${CMAKE_MATCH_1}")
            endif()
        endif()
    endforeach()
    set(${out_var} "${newest}" PARENT_SCOPE)
endfunction()

# Latest version of <repo>, read from its SHA256SUMS; "" on failure unless
# <required>.
function(_rp6502_latest repo regex required out_var)
    get_property(version GLOBAL PROPERTY RP6502_LATEST_${repo})
    if("${version}" STREQUAL "")
        get_filename_component(stem "${repo}" NAME)
        set(sums "${RP6502_TOOLS_DIR}/${stem}-latest.SHA256SUMS.tmp")
        set(url "https://github.com/${repo}/releases/latest/download/SHA256SUMS")
        _rp6502_download("${url}" "${sums}" "" result text)
        set(version "")
        if(result STREQUAL "ok")
            _rp6502_read_sums("${sums}" assets)
            file(REMOVE "${sums}")
            foreach(asset IN LISTS assets)
                string(REGEX REPLACE "=[0-9a-fA-F]+$" "" asset_name "${asset}")
                if(asset_name MATCHES "${regex}")
                    set(version "${CMAKE_MATCH_1}")
                endif()
            endforeach()
            if(version STREQUAL "")
                set(text "${url} lists no file that matches ${regex}")
            endif()
        endif()
        if(version STREQUAL "")
            if(required)
                message(FATAL_ERROR "Cannot find the latest release of ${repo}.\n${text}")
            endif()
            message(NOTICE "No emulator: cannot find the latest release of ${repo}.\n${text}")
            set(${out_var} "" PARENT_SCOPE)
            return()
        endif()
        set_property(GLOBAL PROPERTY RP6502_LATEST_${repo} "${version}")
    endif()
    set(${out_var} "${version}" PARENT_SCOPE)
endfunction()

# <names> in order of preference: first in tools/, else first in the release
# (Windows on Arm takes x64 when there is no arm64). None and not <required>:
# writes tools/<first name>.unsupported.
function(_rp6502_fetch_release repo version names required out_var)
    list(GET names 0 name)
    set(record "${RP6502_TOOLS_DIR}/${name}.unsupported")
    set(${out_var} "" PARENT_SCOPE)
    foreach(each IN LISTS names)
        if(EXISTS "${RP6502_TOOLS_DIR}/${each}")
            set(${out_var} "${RP6502_TOOLS_DIR}/${each}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    if(EXISTS "${record}")
        file(READ "${record}" text)
        message(NOTICE "No emulator: ${text}")
        return()
    endif()
    set(base "https://github.com/${repo}/releases/download/v${version}")
    get_filename_component(stem "${repo}" NAME)
    set(sums "${RP6502_TOOLS_DIR}/${stem}-${version}.SHA256SUMS.tmp")
    _rp6502_download("${base}/SHA256SUMS" "${sums}" "" result text)
    if(result STREQUAL "missing")
        message(FATAL_ERROR "${repo} has no release v${version}.")
    endif()
    set(hash "")
    if(result STREQUAL "ok")
        _rp6502_read_sums("${sums}" assets)
        file(REMOVE "${sums}")
        foreach(each IN LISTS names)
            foreach(asset IN LISTS assets)
                if(hash STREQUAL "" AND asset MATCHES "^(.+)=([0-9a-fA-F]+)$"
                        AND CMAKE_MATCH_1 STREQUAL each)
                    set(hash "${CMAKE_MATCH_2}")
                    set(name "${each}")
                endif()
            endforeach()
        endforeach()
        if(hash STREQUAL "")
            set(text "release v${version} of ${repo} has no ${name}.")
            if(required)
                message(FATAL_ERROR "The ${text}")
            endif()
            file(WRITE "${record}" "${text}\n")
            message(NOTICE "No emulator: ${text}")
            return()
        endif()
        set(file "${RP6502_TOOLS_DIR}/${name}")
        message(STATUS "Fetching tools/${name}")
        _rp6502_download("${base}/${name}" "${file}.tmp" "${hash}" result text)
    endif()
    if(NOT result STREQUAL "ok")
        if(required)
            message(FATAL_ERROR "Cannot fetch tools/${name}.\n${text}")
        endif()
        message(NOTICE "No emulator: cannot fetch tools/${name}.\n${text}")
        return()
    endif()
    file(RENAME "${file}.tmp" "${file}")
    set(${out_var} "${file}" PARENT_SCOPE)
endfunction()

# Sets <out_var> to ok, missing (HTTP 404) or failed; <text_var> to the reason.
function(_rp6502_download url file sha256 out_var text_var)
    file(DOWNLOAD "${url}" "${file}"
        STATUS status
        LOG log
        TLS_VERIFY ON
        INACTIVITY_TIMEOUT 30
    )
    list(GET status 0 code)
    list(GET status 1 text)
    # The last status line is the answer after any redirects.
    string(REGEX MATCHALL "HTTP/[0-9.]+ [0-9][0-9][0-9]" answers "${log}")
    set(answer "")
    if(answers)
        list(GET answers -1 answer)
        string(REGEX REPLACE "^HTTP/[0-9.]+ " "" answer "${answer}")
    endif()
    set(result ok)
    if(NOT code EQUAL 0)
        file(REMOVE "${file}")
        set(result failed)
        # curl reports an error answer as 22.
        if(code EQUAL 22)
            set(text "HTTP ${answer}")
            if(answer STREQUAL "404")
                set(result missing)
            endif()
        endif()
    elseif(NOT sha256 STREQUAL "")
        file(SHA256 "${file}" got)
        string(TOLOWER "${sha256}" expected)
        if(NOT got STREQUAL expected)
            file(REMOVE "${file}")
            set(result failed)
            set(text "wrong contents, SHA256 ${got} where ${expected} was expected")
        endif()
    endif()
    set(${out_var} ${result} PARENT_SCOPE)
    set(${text_var} "${url}: ${text}" PARENT_SCOPE)
endfunction()

# Unpacks <archive> once into build/tools/<stem>/.
function(_rp6502_unpack archive out_var)
    get_filename_component(name "${archive}" NAME)
    string(REGEX REPLACE "\\.(zip|tar\\.gz)$" "" stem "${name}")
    set(folder "${RP6502_PROJECT_DIR}/build/tools/${stem}")
    if(NOT IS_DIRECTORY "${folder}")
        # The rename comes last, so an interrupted unpack leaves no folder.
        set(tmp "${folder}.tmp")
        file(REMOVE_RECURSE "${tmp}")
        file(MAKE_DIRECTORY "${tmp}")
        execute_process(
            COMMAND "${CMAKE_COMMAND}" -E tar xf "${archive}"
            WORKING_DIRECTORY "${tmp}"
            RESULT_VARIABLE result
            ERROR_VARIABLE error
        )
        if(NOT result STREQUAL "0")
            file(REMOVE_RECURSE "${tmp}")
            message(FATAL_ERROR "Cannot unpack ${archive}\n${error}")
        endif()
        file(RENAME "${tmp}" "${folder}")
    endif()
    set(${out_var} "${folder}" PARENT_SCOPE)
endfunction()

# Hard link, else copy; kept when size and time match. An empty <file>
# removes <link>.
function(_rp6502_link file link)
    if(file STREQUAL "")
        file(REMOVE "${link}")
        return()
    endif()
    if(EXISTS "${link}")
        file(SIZE "${file}" size)
        file(SIZE "${link}" link_size)
        file(TIMESTAMP "${file}" time "%s" UTC)
        file(TIMESTAMP "${link}" link_time "%s" UTC)
        if(size EQUAL link_size AND time STREQUAL link_time)
            return()
        endif()
    endif()
    get_filename_component(folder "${link}" DIRECTORY)
    file(MAKE_DIRECTORY "${folder}")
    # Rename last, so a running <link> is never half-written.
    set(tmp "${link}.tmp")
    file(REMOVE_RECURSE "${tmp}" "${tmp}.d")
    file(CREATE_LINK "${file}" "${tmp}" RESULT result)
    if(NOT result STREQUAL "0")
        # file(COPY) keeps the time of the file, which the check above reads.
        file(COPY "${file}" DESTINATION "${tmp}.d")
        get_filename_component(name "${file}" NAME)
        file(RENAME "${tmp}.d/${name}" "${tmp}")
        file(REMOVE_RECURSE "${tmp}.d")
    endif()
    file(RENAME "${tmp}" "${link}" RESULT result)
    if(NOT result STREQUAL "0")
        file(REMOVE "${tmp}")
        message(NOTICE "Cannot replace ${link}. Close the emulator, then configure again.\n${result}")
    endif()
endfunction()

# Adds BASIC to the link of the BASIC target <target> of source folder <dir>.
function(_rp6502_basic_finish target dir)
    _rp6502_resolve(BASIC TARGET ${target} "${dir}" basic source)
    get_target_property(binary ${target} BINARY_DIR)
    # Changes only with BASIC, so make relinks for a new BASIC older than
    # the ROM.
    set(record "${binary}/CMakeFiles/${target}.basic/basic.txt")
    file(CONFIGURE OUTPUT "${record}" CONTENT "${basic}\n")
    get_target_property(assets ${target} RP6502_ASSET_ROMS)
    if(NOT assets)
        set(assets)
    endif()
    target_link_options(${target} PRIVATE "${basic}" ${assets})
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS
        "${basic}" "${record}" ${assets})
endfunction()

# Writes the page and the emulator files that the build of web/<zip> copies.
function(_rp6502_web_finish zip)
    string(REGEX REPLACE "\\.zip$" "" name "${zip}")
    get_property(target GLOBAL PROPERTY RP6502_WEB_TARGET_${name})
    get_property(dir GLOBAL PROPERTY RP6502_WEB_DIR_${name})
    get_property(page GLOBAL PROPERTY RP6502_WEB_PAGE_${name})
    get_property(script GLOBAL PROPERTY RP6502_WEB_SCRIPT_${name})
    get_property(folder_files GLOBAL PROPERTY RP6502_WEB_FILES_${name})
    set(caller "rp6502_web(${target})")
    get_target_property(src ${target} SOURCE_DIR)
    _rp6502_resolve(WEB TARGET ${target} "${src}" web_player source)

    file(REMOVE_RECURSE "${dir}/emulator")
    file(ARCHIVE_EXTRACT INPUT "${web_player}" DESTINATION "${dir}/emulator"
        PATTERNS rp6502.js rp6502.wasm index.html)
    foreach(part rp6502.js rp6502.wasm index.html)
        if(NOT EXISTS "${dir}/emulator/${part}")
            message(FATAL_ERROR "${caller}: ${web_player} has no ${part} at its root.")
        endif()
    endforeach()
    if(NOT page)
        set(page "${dir}/emulator/index.html")
    endif()

    file(READ "${page}" html)
    string(FIND "${html}" "<script src=\"rp6502.js\"" at)
    if(at LESS 0)
        message(FATAL_ERROR "${caller}: ${page} has no <script src=\"rp6502.js\">.")
    endif()
    string(SUBSTRING "${html}" ${at} -1 tail)
    string(FIND "${tail}" "</script>" end)
    if(end LESS 0)
        message(FATAL_ERROR "${caller}: ${page} has no </script> after <script src=\"rp6502.js\">.")
    endif()
    math(EXPR at "${at} + ${end} + 9")
    string(SUBSTRING "${html}" 0 ${at} head)
    string(SUBSTRING "${html}" ${at} -1 tail)
    set(html "${head}${script}${tail}")
    # index.html is rewritten only on a change, so the zip is not rebuilt.
    set(written)
    if(EXISTS "${dir}/index.html")
        file(READ "${dir}/index.html" written)
    endif()
    if(NOT written STREQUAL html)
        file(WRITE "${dir}/index.html" "${html}")
    endif()
    file(SHA256 "${web_player}" web_hash)
    string(REPLACE ";" "\n" listed "${folder_files}")
    file(CONFIGURE OUTPUT "${dir}/sources.txt"
        CONTENT "${web_player} ${web_hash}\n${listed}\n" @ONLY)
    # The publish workflow reads this to screenshot with the same emulator.
    file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/CMakeFiles/${name}.emulator"
        CONTENT "${source}\n" @ONLY)
endfunction()

# Runs at the end of configure, after every setting is made.
function(_rp6502_finish)
    get_property(targets GLOBAL PROPERTY RP6502_TARGETS)
    foreach(target IN LISTS targets)
        get_target_property(dir ${target} SOURCE_DIR)
        get_target_property(folder ${target} RUNTIME_OUTPUT_DIRECTORY)
        _rp6502_resolve(EMU TARGET ${target} "${dir}" emu source)
        _rp6502_link("${emu}" "${folder}/${RP6502_EMU_NAME}")
        get_target_property(basic ${target} RP6502_BASIC_TARGET)
        if(basic)
            _rp6502_basic_finish(${target} "${dir}")
        endif()
    endforeach()
    get_property(zips GLOBAL PROPERTY RP6502_WEB_ZIPS)
    foreach(zip IN LISTS zips)
        _rp6502_web_finish("${zip}")
    endforeach()
    get_property(tests GLOBAL PROPERTY RP6502_TESTS)
    foreach(name IN LISTS tests)
        get_property(dir GLOBAL PROPERTY RP6502_TEST_DIR_${name})
        set(folder "${CMAKE_BINARY_DIR}/test/${name}")
        _rp6502_resolve(EMU TEST ${name} "${dir}" emu source)
        _rp6502_link("${emu}" "${folder}/${RP6502_EMU_NAME}")
    endforeach()
    # ctest does not build ROMs; the test/ lock keeps two ctest runs apart.
    set(build "${CMAKE_COMMAND}" -P "${RP6502_TOOLS_DIR}/rp6502.cmake" -- build "${CMAKE_BINARY_DIR}")
    get_property(all GLOBAL PROPERTY RP6502_TEST_ALL)
    if(all)
        add_test(NAME rp6502.build COMMAND ${build})
        set_tests_properties(rp6502.build PROPERTIES FIXTURES_SETUP rp6502.build)
    endif()
    get_property(targets GLOBAL PROPERTY RP6502_TEST_TARGETS)
    list(REMOVE_DUPLICATES targets)
    foreach(target IN LISTS targets)
        add_test(NAME rp6502.build.${target} COMMAND ${build} ${target})
        set_tests_properties(rp6502.build.${target} PROPERTIES FIXTURES_SETUP rp6502.build.${target})
    endforeach()
    # A new release in tools/ reruns configure at the next build.
    file(GLOB releases CONFIGURE_DEPENDS
        "${RP6502_TOOLS_DIR}/rp6502-*" "${RP6502_TOOLS_DIR}/msbasic-*")
endfunction()

# Used by the commands and the tool update

# Reads sha256sum(1) output as a list of name=hash.
function(_rp6502_read_sums file out_var)
    file(STRINGS "${file}" lines)
    set(entries)
    foreach(line IN LISTS lines)
        if(line MATCHES "^([0-9a-fA-F]+)[ \t]+([^ \t/\\\\]+)$")
            list(APPEND entries "${CMAKE_MATCH_2}=${CMAKE_MATCH_1}")
        endif()
    endforeach()
    set(${out_var} "${entries}" PARENT_SCOPE)
endfunction()

# Sets RP6502_HOST_SUFFIX (preferred first), RP6502_HOST_MEMBER and
# RP6502_EMU_NAME.
# Windows on Arm falls back to x64; old releases named x64 windows.zip.
# The registry is read because an x64 CMake sees AMD64 everywhere else.
function(_rp6502_host)
    set(suffix)
    set(member "rp6502-emu")
    set(exe "rp6502-emu")
    # Not OS_NAME: it is macOS, not Darwin, on a Mac.
    if(CMAKE_HOST_WIN32)
        cmake_host_system_information(RESULT arch QUERY WINDOWS_REGISTRY
            "HKLM/SYSTEM/CurrentControlSet/Control/Session Manager/Environment"
            VALUE PROCESSOR_ARCHITECTURE)
        set(suffix "windows-x64.zip;windows.zip")
        if(arch STREQUAL "ARM64")
            set(suffix "windows-arm64.zip;windows-x64.zip;windows.zip")
        endif()
        set(member "rp6502-emu.exe")
        set(exe "rp6502-emu.exe")
    elseif(CMAKE_HOST_APPLE)
        set(suffix "macos.zip")
        set(member "rp6502-emu.app/Contents/MacOS/rp6502-emu")
    else()
        cmake_host_system_information(RESULT host QUERY OS_NAME)
        cmake_host_system_information(RESULT machine QUERY OS_PLATFORM)
        if(host STREQUAL "Linux")
            set(suffix "linux-${machine}.tar.gz")
        endif()
    endif()
    set(RP6502_HOST_SUFFIX "${suffix}" PARENT_SCOPE)
    set(RP6502_HOST_MEMBER "${member}" PARENT_SCOPE)
    set(RP6502_EMU_NAME "${exe}" PARENT_SCOPE)
endfunction()

# Internal helpers of the tool update

# Fetches tools/<name> to <name>.tmp, checked against <hash> if given.
function(_rp6502_fetch_tool name hash)
    set_property(GLOBAL APPEND PROPERTY RP6502_FETCHED "${RP6502_TOOLS_DIR}/${name}.tmp")
    set(url "https://raw.githubusercontent.com/${RP6502_TOOLS_REPO}/${RP6502_TOOLS_REF}/tools/${name}")
    set(out "${RP6502_TOOLS_DIR}/${name}")
    message(STATUS "Fetching tools/${name}")
    file(DOWNLOAD "${url}" "${out}.tmp"
        STATUS status
        TLS_VERIFY ON
        INACTIVITY_TIMEOUT 30
    )
    list(GET status 0 code)
    list(GET status 1 text)
    file(SIZE "${out}.tmp" size)
    if(NOT code EQUAL 0 OR size EQUAL 0)
        _rp6502_fetch_drop()
        message(FATAL_ERROR "Cannot fetch ${url}\n${text}")
    endif()
    if(hash)
        file(SHA256 "${out}.tmp" got)
        string(TOLOWER "${hash}" hash)
        if(NOT got STREQUAL hash)
            _rp6502_fetch_drop()
            message(FATAL_ERROR
                "Wrong contents for tools/${name}\n"
                "expected ${hash}\n"
                "     got ${got}")
        endif()
    endif()
endfunction()

# Removes every .tmp fetched so far, before a failed fetch stops the update.
function(_rp6502_fetch_drop)
    get_property(files GLOBAL PROPERTY RP6502_FETCHED)
    file(REMOVE ${files})
endfunction()

# Sets <out_var> to the name=hash list of tools/SHA256SUMS.
function(_rp6502_fetch_sums out_var)
    _rp6502_fetch_tool(SHA256SUMS "")
    _rp6502_read_sums("${RP6502_TOOLS_DIR}/SHA256SUMS.tmp" files)
    file(REMOVE "${RP6502_TOOLS_DIR}/SHA256SUMS.tmp")
    if(NOT files)
        message(FATAL_ERROR "tools/SHA256SUMS lists nothing to fetch.")
    endif()
    set(${out_var} "${files}" PARENT_SCOPE)
endfunction()

# Updates the emulator, web player and BASIC that tools/ already has.
function(_rp6502_update)
    set(emu)
    if(RP6502_HOST_SUFFIX)
        # .unsupported counts, so the latest release is tried again.
        foreach(suffix IN LISTS RP6502_HOST_SUFFIX)
            file(GLOB found
                "${RP6502_TOOLS_DIR}/rp6502-*-${suffix}"
                "${RP6502_TOOLS_DIR}/rp6502-*-${suffix}.unsupported")
            list(APPEND emu ${found})
        endforeach()
    endif()
    file(GLOB web "${RP6502_TOOLS_DIR}/rp6502-*-web.zip")
    if(emu OR web)
        _rp6502_latest("${RP6502_TOOLS_REPO}" "^rp6502-(.+)-web\\.zip$" TRUE version)
    endif()
    if(emu)
        set(names)
        foreach(suffix IN LISTS RP6502_HOST_SUFFIX)
            list(APPEND names "rp6502-${version}-${suffix}")
        endforeach()
        _rp6502_fetch_release("${RP6502_TOOLS_REPO}" "${version}" "${names}" FALSE file)
    endif()
    if(web)
        _rp6502_fetch_release("${RP6502_TOOLS_REPO}" "${version}"
            "rp6502-${version}-web.zip" TRUE file)
    endif()
    file(GLOB found "${RP6502_TOOLS_DIR}/msbasic-*.zip")
    if(found)
        _rp6502_latest("${RP6502_BASIC_REPO}" "^msbasic-(.+)\\.zip$" TRUE version)
        _rp6502_fetch_release("${RP6502_BASIC_REPO}" "${version}"
            "msbasic-${version}.zip" TRUE file)
    endif()
endfunction()

function(_rp6502_hook_tasks_json)
    set(file "${RP6502_PROJECT_DIR}/.vscode/tasks.json")
    if(NOT EXISTS "${file}")
        return()
    endif()
    file(READ "${file}" json)
    if(json MATCHES "RP6502: update tools")
        return()
    endif()
    # Spliced as text: string(JSON) rejects trailing commas and drops comments.
    set(task [==[

        {
            "label": "RP6502: update tools",
            "type": "process",
            "command": "cmake",
            "args": [
                "-P",
                "${workspaceFolder}/tools/rp6502.cmake"
            ],
            "presentation": {
                "reveal": "always",
                "panel": "dedicated"
            },
            "problemMatcher": []
        },]==])
    string(FIND "${json}" "\"tasks\"" tasks_at)
    if(tasks_at LESS 0)
        message(NOTICE "Add an \"RP6502: update tools\" task to .vscode/tasks.json by hand.")
        return()
    endif()
    string(SUBSTRING "${json}" ${tasks_at} -1 tail)
    string(FIND "${tail}" "[" bracket_at)
    if(bracket_at LESS 0)
        message(NOTICE "Add an \"RP6502: update tools\" task to .vscode/tasks.json by hand.")
        return()
    endif()
    math(EXPR cut "${tasks_at} + ${bracket_at} + 1")
    string(SUBSTRING "${json}" 0 ${cut} head)
    string(SUBSTRING "${json}" ${cut} -1 rest)
    file(WRITE "${file}" "${head}${task}${rest}")
    message(STATUS "Added the update task to .vscode/tasks.json")
endfunction()

# Renames old launch.json entries, replaces old RP6502-EMU, adds RP6502-WEB.
function(_rp6502_hook_launch_json)
    set(file "${RP6502_PROJECT_DIR}/.vscode/launch.json")
    if(NOT EXISTS "${file}")
        return()
    endif()
    file(READ "${file}" before)
    string(REPLACE "\"RP6502 (Emulator)\"" "\"RP6502-EMU\"" json "${before}")
    string(REPLACE "\"RP6502 (Hardware)\"" "\"RP6502-PICO\"" json "${json}")
    string(REPLACE "\"RP6502 (Web)\"" "\"RP6502-WEB\"" json "${json}")
    if(NOT json STREQUAL before)
        file(WRITE "${file}" "${json}")
        message(STATUS "Renamed the entries of .vscode/launch.json")
    endif()
    # Older tools' RP6502-EMU ran the emulator through rp6502.py.
    set(old_emu [==[
        {
            "name": "RP6502-EMU",
            "type": "lldb-dap",
            "request": "launch",
            "debugAdapterExecutable": "/usr/bin/env",
            "debugAdapterArgs": [
                "python3",
                "${workspaceFolder}/tools/rp6502.py",
                "-c",
                "${workspaceFolder}/.rp6502",
                "emu"
            ],
            "windows": {
                "debugAdapterExecutable": "${env:ComSpec}",
                "debugAdapterArgs": [
                    "/c",
                    "python",
                    "${workspaceFolder}\\tools\\rp6502.py",
                    "-c",
                    "${workspaceFolder}\\.rp6502",
                    "emu"
                ]
            },
            "program": "${command:cmake.launchTargetPath}.rp6502",
            "stopOnEntry": false,
            "stopOnExit": true
        },
]==])
    set(emu [==[
        {
            "name": "RP6502-EMU",
            "type": "lldb-dap",
            "request": "launch",
            "debugAdapterExecutable": "${command:cmake.launchTargetDirectory}/rp6502-emu",
            "debugAdapterArgs": [
                "--dap",
                "--ini",
                "${workspaceFolder}/.rp6502"
            ],
            "windows": {
                "debugAdapterExecutable": "${command:cmake.launchTargetDirectory}/rp6502-emu.exe"
            },
            "program": "${command:cmake.launchTargetPath}.rp6502",
            "args": [],
            "stopOnEntry": false,
            "stopOnExit": true
        },
]==])
    string(FIND "${json}" "${old_emu}" old_at)
    if(old_at GREATER_EQUAL 0)
        string(REPLACE "${old_emu}" "${emu}" json "${json}")
        file(WRITE "${file}" "${json}")
        message(STATUS "Replaced the RP6502-EMU entry of .vscode/launch.json")
    elseif(json MATCHES "\"RP6502-EMU\"" AND NOT json MATCHES "cmake\\.launchTargetDirectory")
        message(NOTICE
            "Change the RP6502-EMU entry of .vscode/launch.json by hand to this:\n${emu}")
    endif()
    # Appended last, so the entry F5 starts does not change.
    set(entry [==[
        {
            "name": "RP6502-WEB",
            "type": "debugpy",
            "request": "launch",
            "console": "internalConsole",
            "module": "http.server",
            "args": [
                "--bind",
                "127.0.0.1",
                "--directory",
                "${command:cmake.buildDirectory}/web",
                "0"
            ],
            "env": {
                "PYTHONUNBUFFERED": "1"
            },
            "preLaunchTask": "CMake: build",
            "serverReadyAction": {
                "pattern": "\\((https?://\\S+)\\)",
                "uriFormat": "%s",
                "action": "openExternally"
            },
        },
]==])
    # Older tools' RP6502-WEB ran rp6502.py web, which no longer exists.
    set(old_entry [==[
        {
            "name": "RP6502-WEB",
            "type": "debugpy",
            "request": "launch",
            "console": "integratedTerminal",
            "program": "${workspaceFolder}/tools/rp6502.py",
            "args": [
                "web",
                "${command:cmake.launchTargetPath}"
            ],
        },
]==])
    string(FIND "${json}" "${old_entry}" old_at)
    if(old_at GREATER_EQUAL 0)
        string(REPLACE "${old_entry}" "${entry}" json "${json}")
        file(WRITE "${file}" "${json}")
        message(STATUS "Replaced the RP6502-WEB entry of .vscode/launch.json")
    endif()
    if(json MATCHES "\"RP6502-WEB\"")
        return()
    endif()
    # Finds the ] closing configurations and the last code before it.
    set(end_at -1)
    string(FIND "${json}" "\"configurations\"" at)
    if(at GREATER_EQUAL 0)
        string(SUBSTRING "${json}" ${at} -1 tail)
        string(FIND "${tail}" "[" open_at)
        if(open_at GREATER_EQUAL 0)
            math(EXPR last_at "${at} + ${open_at}")
            math(EXPR i "${last_at} + 1")
            string(LENGTH "${json}" length)
            set(depth 1)
            set(state code)
            while(i LESS length)
                string(SUBSTRING "${json}" ${i} 2 pair)
                string(SUBSTRING "${pair}" 0 1 c)
                if(state STREQUAL "string")
                    if(c STREQUAL "\\")
                        math(EXPR i "${i} + 1")
                    elseif(c STREQUAL "\"")
                        set(state code)
                        set(last_at ${i})
                    endif()
                elseif(state STREQUAL "line")
                    if(c STREQUAL "\n")
                        set(state code)
                    endif()
                elseif(state STREQUAL "block")
                    if(pair STREQUAL "*/")
                        set(state code)
                        math(EXPR i "${i} + 1")
                    endif()
                elseif(c STREQUAL "\"")
                    set(state string)
                elseif(pair STREQUAL "//")
                    set(state line)
                elseif(pair STREQUAL "/*")
                    set(state block)
                elseif(c STREQUAL "[")
                    math(EXPR depth "${depth} + 1")
                    set(last_at ${i})
                elseif(c STREQUAL "]")
                    math(EXPR depth "${depth} - 1")
                    if(depth EQUAL 0)
                        set(end_at ${i})
                        break()
                    endif()
                    set(last_at ${i})
                elseif(NOT c MATCHES "^[ \t\r\n]$")
                    set(last_at ${i})
                endif()
                math(EXPR i "${i} + 1")
            endwhile()
        endif()
    endif()
    if(end_at LESS 0)
        message(NOTICE "Add an \"RP6502-WEB\" entry to .vscode/launch.json by hand.")
        return()
    endif()
    math(EXPR cut "${last_at} + 1")
    string(SUBSTRING "${json}" 0 ${cut} head)
    string(SUBSTRING "${json}" ${cut} -1 rest)
    if(head MATCHES "}$")
        string(APPEND head ",")
    endif()
    string(REGEX REPLACE "^[ \t]*\n" "" rest "${rest}")
    if(rest MATCHES "^]")
        string(PREPEND rest "    ")
    endif()
    file(WRITE "${file}" "${head}\n${entry}${rest}")
    message(STATUS "Added the web entry to .vscode/launch.json")
endfunction()

# Swaps old emulator lines of .gitignore for emulator, web and BASIC lines.
function(_rp6502_hook_gitignore)
    set(file "${RP6502_PROJECT_DIR}/.gitignore")
    if(NOT EXISTS "${file}")
        return()
    endif()
    file(READ "${file}" before)
    if(NOT before MATCHES "\n$")
        string(APPEND before "\n")
    endif()
    string(REGEX REPLACE "(^|\n)/tools/rp6502-emu\\.\\*\r?\n" "\\1" text "${before}")
    string(REGEX REPLACE "(^|\n)/tools/rp6502-emu(\r?\n)"
        "\\1/tools/rp6502-*\\2/tools/msbasic-*\\2" text "${text}")
    if(NOT text STREQUAL before)
        file(WRITE "${file}" "${text}")
        message(STATUS "Changed the tools lines of .gitignore")
    endif()
endfunction()

# Rewrites rp6502_map() calls as rp6502_align(); other forms keep the warning.
function(_rp6502_hook_cmakelists)
    set(file "${RP6502_PROJECT_DIR}/CMakeLists.txt")
    if(NOT EXISTS "${file}")
        return()
    endif()
    file(READ "${file}" before)
    set(text "${before}")
    set(space "[ \t\r\n]")
    set(call "rp6502_map\\(${space}*([A-Za-z0-9_.+-]+)${space}+(\"[^\"]*\"|[^ \t\r\n()\"]+)")
    string(APPEND call "${space}+\"([^\"]*)\"(${space}+\"([^\"]*)\")?${space}*\\)")
    while(text MATCHES "${call}")
        set(old "${CMAKE_MATCH_0}")
        set(target "${CMAKE_MATCH_1}")
        set(regex "${CMAKE_MATCH_3}")
        if(CMAKE_MATCH_4)
            set(regex "(?!(?:${CMAKE_MATCH_5})$)(?:${regex})")
        endif()
        set(new "rp6502_align(${target} \"${regex}\")")
        string(REPLACE "${old}" "${new}" text "${text}")
        message(STATUS "CMakeLists.txt: ${new}")
    endwhile()
    if(NOT text STREQUAL before)
        file(WRITE "${file}" "${text}")
    endif()
endfunction()

# Sets <out> to the words after -- of cmake -P.
function(_rp6502_script_args out)
    set(words)
    set(found FALSE)
    math(EXPR last "${CMAKE_ARGC} - 1")
    foreach(i RANGE ${last})
        if(found)
            list(APPEND words "${CMAKE_ARGV${i}}")
        elseif(CMAKE_ARGV${i} STREQUAL "--")
            set(found TRUE)
        endif()
    endforeach()
    set(${out} "${words}" PARENT_SCOPE)
endfunction()

# Runs <command> holding the lock of <folder>, so runs take turns.
# CMake before 3.29 cannot choose its exit code, so failures exit 1.
function(_rp6502_locked folder)
    file(LOCK "${folder}" DIRECTORY GUARD PROCESS RESULT_VARIABLE busy TIMEOUT 0)
    if(NOT busy STREQUAL "0")
        message(STATUS "Waiting for another run to finish with ${folder}")
        file(LOCK "${folder}" DIRECTORY GUARD PROCESS)
    endif()
    if(RP6502_SAVE_FILE)
        file(REMOVE "${RP6502_SAVE_FILE}")
    endif()
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE code)
    if(code STREQUAL "0")
        return()
    endif()
    # The text of a signal, or of a command that did not start.
    if(NOT code MATCHES "^[0-9]+$")
        message(FATAL_ERROR "${code}")
    endif()
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.29)
        cmake_language(EXIT ${code})
    endif()
    message(FATAL_ERROR "Exit code ${code}")
endfunction()

# Code run at include.

# cmake -P with words after -- runs for rp6502_test(), never the update:
#   test <folder> <command>...  a test, with <folder>/save.sav removed first
#   build <folder> [<target>]   cmake --build <folder>, one at a time
if(CMAKE_SCRIPT_MODE_FILE)
    _rp6502_script_args(rp6502_words)
    if(rp6502_words)
        list(POP_FRONT rp6502_words rp6502_verb rp6502_folder)
        # By its length, since a command such as false is false to if().
        list(LENGTH rp6502_words rp6502_count)
        if(rp6502_verb STREQUAL "test" AND rp6502_count GREATER 0)
            set(RP6502_SAVE_FILE "${rp6502_folder}/save.sav")
            _rp6502_locked("${rp6502_folder}" ${rp6502_words})
        elseif(rp6502_verb STREQUAL "build" AND rp6502_count LESS 2)
            if(rp6502_words)
                list(PREPEND rp6502_words --target)
            endif()
            _rp6502_locked("${rp6502_folder}/test" "${CMAKE_COMMAND}" --build "${rp6502_folder}" ${rp6502_words})
        else()
            message(FATAL_ERROR "cmake -P rp6502.cmake [-- test <folder> <command>... | -- build <folder> [<target>]]")
        endif()
        return()
    endif()
endif()

# cmake -P updates the tools and includes the new file when it changed.
if(CMAKE_SCRIPT_MODE_FILE AND NOT RP6502_TOOLS_RELOADED)
    file(SHA256 "${CMAKE_CURRENT_LIST_FILE}" rp6502_tools_before)
    _rp6502_fetch_sums(rp6502_tools_files)
    # Fetch and check all before renaming any, so tools/ is never half updated.
    set(rp6502_tools_names)
    foreach(entry IN LISTS rp6502_tools_files)
        string(REGEX MATCH "^(.+)=([0-9a-fA-F]+)$" ignored "${entry}")
        list(APPEND rp6502_tools_names "${CMAKE_MATCH_1}")
        _rp6502_fetch_tool("${CMAKE_MATCH_1}" "${CMAKE_MATCH_2}")
    endforeach()
    foreach(name IN LISTS rp6502_tools_names)
        file(RENAME "${RP6502_TOOLS_DIR}/${name}.tmp" "${RP6502_TOOLS_DIR}/${name}")
    endforeach()
    set(RP6502_TOOLS_FETCHED TRUE)
    file(SHA256 "${CMAKE_CURRENT_LIST_FILE}" rp6502_tools_after)
    if(NOT rp6502_tools_after STREQUAL rp6502_tools_before)
        set(RP6502_TOOLS_RELOADED TRUE)
        include("${CMAKE_CURRENT_LIST_FILE}")
        return()
    endif()
endif()

_rp6502_host()

# Older tools kept one emulator in tools/, which no version uses.
file(REMOVE
    "${RP6502_TOOLS_DIR}/rp6502-emu"
    "${RP6502_TOOLS_DIR}/rp6502-emu.exe"
    "${RP6502_TOOLS_DIR}/rp6502-emu.unsupported")

# RP6502_TOOLS_FETCHED is set by the update above or by the bootstrap.
if(RP6502_TOOLS_FETCHED)
    _rp6502_hook_tasks_json()
    _rp6502_hook_launch_json()
    _rp6502_hook_gitignore()
    _rp6502_hook_cmakelists()
    _rp6502_update()
endif()

if(CMAKE_SCRIPT_MODE_FILE)
    return()
endif()

# ctest finds tests only when the top folder enables testing.
enable_testing()

# Deferred to the end of the top folder, after every version is set.
get_property(rp6502_deferred GLOBAL PROPERTY RP6502_DEFERRED)
if(NOT rp6502_deferred)
    set_property(GLOBAL PROPERTY RP6502_DEFERRED TRUE)
    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _rp6502_finish)
endif()
unset(rp6502_deferred)

if(DEFINED CC65_TARGET_SYSTEM)
    find_package(cc65 REQUIRED)
elseif(DEFINED LLVM_MOS_PLATFORM)
    find_package(llvm-mos-sdk REQUIRED)
elseif(NOT RP6502_BASIC AND NOT RP6ASM)
    message(FATAL_ERROR
        "No compiler selected.\n"
        "Configure with a CMake preset; cmake --list-presets shows them. "
        "Without presets, set CC65_TARGET_SYSTEM or LLVM_MOS_PLATFORM, "
        "RP6502_BASIC for a BASIC project, or RP6ASM for one in assembly.")
endif()

# BASIC is a CMake language so cmake.launchTargetPath resolves its programs.
set(rp6502_basic_dir "${CMAKE_BINARY_DIR}/CMakeFiles/rp6502-basic")
file(WRITE "${rp6502_basic_dir}/CMakeDetermineBASICCompiler.cmake" [=[
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(CMAKE_BASIC_COMPILER "${Python3_EXECUTABLE}")
configure_file("${CMAKE_CURRENT_LIST_DIR}/CMakeBASICCompiler.cmake.in"
    "${CMAKE_PLATFORM_INFO_DIR}/CMakeBASICCompiler.cmake" @ONLY)
set(CMAKE_BASIC_COMPILER_ENV_VAR "")
]=])
file(WRITE "${rp6502_basic_dir}/CMakeBASICCompiler.cmake.in" [=[
set(CMAKE_BASIC_COMPILER "@CMAKE_BASIC_COMPILER@")
set(CMAKE_BASIC_COMPILER_LOADED 1)
set(CMAKE_BASIC_SOURCE_FILE_EXTENSIONS "")
set(CMAKE_BASIC_OUTPUT_EXTENSION .rp6502)
set(CMAKE_BASIC_COMPILER_ENV_VAR "")
]=])
# The executable is empty; the ROM is <TARGET>.rp6502, as for C.
# BASIC comes first, so the program's help asset replaces BASIC's.
file(WRITE "${rp6502_basic_dir}/CMakeBASICInformation.cmake"
"set(CMAKE_BASIC_LINK_EXECUTABLE \"<CMAKE_BASIC_COMPILER> \\\"${RP6502_TOOLS_DIR}/rp6502.py\\\" create -o <TARGET>.rp6502 --replace help <LINK_FLAGS> <OBJECTS>\" \"<CMAKE_COMMAND> -E touch <TARGET>\")
set(CMAKE_BASIC_INFORMATION_LOADED 1)
")
file(WRITE "${rp6502_basic_dir}/CMakeTestBASICCompiler.cmake" "set(CMAKE_BASIC_COMPILER_WORKS 1 CACHE INTERNAL \"\")\n")
# RP6ASM links nothing: rp6502_executable() makes the ROM.
file(WRITE "${rp6502_basic_dir}/CMakeDetermineRP6ASMCompiler.cmake" [=[
set(CMAKE_RP6ASM_COMPILER "${CMAKE_COMMAND}")
configure_file("${CMAKE_CURRENT_LIST_DIR}/CMakeRP6ASMCompiler.cmake.in"
    "${CMAKE_PLATFORM_INFO_DIR}/CMakeRP6ASMCompiler.cmake" @ONLY)
]=])
file(WRITE "${rp6502_basic_dir}/CMakeRP6ASMCompiler.cmake.in" [=[
set(CMAKE_RP6ASM_COMPILER "@CMAKE_RP6ASM_COMPILER@")
set(CMAKE_RP6ASM_COMPILER_LOADED 1)
set(CMAKE_RP6ASM_SOURCE_FILE_EXTENSIONS "")
set(CMAKE_RP6ASM_OUTPUT_EXTENSION .rp6502)
set(CMAKE_RP6ASM_COMPILER_ENV_VAR "")
]=])
file(WRITE "${rp6502_basic_dir}/CMakeRP6ASMInformation.cmake" [=[
set(CMAKE_RP6ASM_LINK_EXECUTABLE "<CMAKE_COMMAND> -E touch <TARGET>")
set(CMAKE_RP6ASM_INFORMATION_LOADED 1)
]=])
file(WRITE "${rp6502_basic_dir}/CMakeTestRP6ASMCompiler.cmake" "set(CMAKE_RP6ASM_COMPILER_WORKS 1 CACHE INTERNAL \"\")\n")
list(APPEND CMAKE_MODULE_PATH "${rp6502_basic_dir}")
unset(rp6502_basic_dir)
