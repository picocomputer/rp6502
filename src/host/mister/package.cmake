# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# cmake -DBUILD=<the fit> -DTREE=<exported tree> -DROM=<sw.bin>
#       -DPKG=<folder> -DZIP=<file> -DBRANCH=<release/branch>
#       -P package.cmake
#
# Lays out the release the way a MiSTer's SD card holds it, under PKG, and
# zips it: the rbf in _Computer/ and the firmware as games/RP6502/boot.rom,
# which Main loads into the core at its start, with credits.txt beside it.
# The rbf is dated as MiSTer's releases are, RP6502_yyyymmdd.rbf, by the
# BUILD_DATE that sys/build_id.tcl wrote for the fit, so the date is the
# one the OSD's V line shows. The rbf and boot.rom also go into the tree's
# releases/, which the export empties.
#
# The tree is then what the branch mister publishes, but for the
# Downloader database that release/db.py writes there: beside the project
# go credits.txt, BRANCH's files, the branch's README.md,
# Template_MiSTer's clean.bat and .gitignore, kept as gitignore so that it
# ignores nothing in this repo, and the license files this repository does
# not vendor; and the license files of release/licenses.cmake, from the
# vendored sources. None of them is read by Quartus, so the fit does not
# wait on them.

include(${CMAKE_CURRENT_LIST_DIR}/release/licenses.cmake)
get_filename_component(root ${CMAKE_CURRENT_LIST_DIR}/../../.. ABSOLUTE)

file(READ ${BUILD}/build_id.v id)
if(NOT id MATCHES "BUILD_DATE \"([0-9][0-9][0-9][0-9][0-9][0-9])\"")
    message(FATAL_ERROR "${BUILD}/build_id.v has no BUILD_DATE")
endif()
set(rbf RP6502_20${CMAKE_MATCH_1}.rbf)

file(REMOVE_RECURSE ${PKG} ${ZIP})
file(MAKE_DIRECTORY ${PKG}/_Computer ${PKG}/games/RP6502 ${TREE}/releases)
file(COPY_FILE ${BUILD}/output_files/RP6502.rbf ${PKG}/_Computer/${rbf})
file(COPY_FILE ${ROM} ${PKG}/games/RP6502/boot.rom)
file(COPY_FILE ${CMAKE_CURRENT_LIST_DIR}/credits.txt
    ${PKG}/games/RP6502/credits.txt)
file(COPY_FILE ${CMAKE_CURRENT_LIST_DIR}/credits.txt ${TREE}/credits.txt)
file(COPY_FILE ${BUILD}/output_files/RP6502.rbf ${TREE}/releases/${rbf})
file(COPY_FILE ${ROM} ${TREE}/releases/boot.rom)
file(GLOB branch_files LIST_DIRECTORIES false RELATIVE ${BRANCH} ${BRANCH}/*)
foreach(name ${branch_files})
    if(name STREQUAL "gitignore")
        file(COPY_FILE ${BRANCH}/${name} ${TREE}/.gitignore)
    else()
        file(COPY_FILE ${BRANCH}/${name} ${TREE}/${name})
    endif()
endforeach()
while(MISTER_LICENSES)
    list(POP_FRONT MISTER_LICENSES name src)
    file(COPY_FILE ${root}/${src} ${TREE}/${name})
endwhile()
execute_process(COMMAND ${CMAKE_COMMAND} -E tar cf ${ZIP} --format=zip
        _Computer games
    WORKING_DIRECTORY ${PKG}
    RESULT_VARIABLE rc)
if(rc)
    message(FATAL_ERROR "zipping ${PKG} failed")
endif()
