# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# cmake -DBUILD=<the fit> -DTREE=<exported tree> -DROM=<sw.bin>
#       -DPKG=<folder> -DZIP=<file> -DBRANCH=<release/branch>
#       -DCREDITS=<credits.txt> -DLICENSE=<the repo's LICENSE>
#       -DHAZARD3=<hazard3's LICENSE>
#       -P package.cmake
#
# Lays out the release the way a MiSTer's SD card holds it, under PKG, and
# zips it: the rbf in _Computer/, the firmware as games/RP6502/boot.rom,
# which Main loads into the core at its start, and the credits as
# docs/RP6502/credits.txt, which the core's Help lists. The rbf is dated
# as MiSTer's releases are, RP6502_yyyymmdd.rbf, by the BUILD_DATE that
# sys/build_id.tcl wrote for the fit, so the date is the one the OSD's V
# line shows. All three also go into the tree's releases/, which the
# export empties; the official distribution installs an undated .txt
# there into docs/<core>/, as it does boot.rom into games/<core>/.
#
# The tree is then what the branch mister publishes, but for the
# Downloader database that release/db.py writes there: beside the project
# go the licenses of what the rbf is built from, each named by its
# license, the repo's as LICENSE.BSD-3 and Hazard3's as
# LICENSE.Apache-2.0, and BRANCH's files, the branch's README.md and
# Template_MiSTer's LICENSE.GPL-2.0, clean.bat and .gitignore, kept as
# gitignore so that it ignores nothing in this repo. None of them is read
# by Quartus, so the fit does not wait on them.

file(READ ${BUILD}/build_id.v id)
if(NOT id MATCHES "BUILD_DATE \"([0-9][0-9][0-9][0-9][0-9][0-9])\"")
    message(FATAL_ERROR "${BUILD}/build_id.v has no BUILD_DATE")
endif()
set(rbf RP6502_20${CMAKE_MATCH_1}.rbf)

file(REMOVE_RECURSE ${PKG} ${ZIP})
file(MAKE_DIRECTORY ${PKG}/_Computer ${PKG}/games/RP6502 ${PKG}/docs/RP6502
    ${TREE}/releases)
file(COPY_FILE ${BUILD}/output_files/RP6502.rbf ${PKG}/_Computer/${rbf})
file(COPY_FILE ${ROM} ${PKG}/games/RP6502/boot.rom)
file(COPY_FILE ${CREDITS} ${PKG}/docs/RP6502/credits.txt)
file(COPY_FILE ${BUILD}/output_files/RP6502.rbf ${TREE}/releases/${rbf})
file(COPY_FILE ${ROM} ${TREE}/releases/boot.rom)
file(COPY_FILE ${CREDITS} ${TREE}/releases/credits.txt)
file(COPY_FILE ${LICENSE} ${TREE}/LICENSE.BSD-3)
file(COPY_FILE ${HAZARD3} ${TREE}/LICENSE.Apache-2.0)
file(GLOB branch_files LIST_DIRECTORIES false RELATIVE ${BRANCH} ${BRANCH}/*)
foreach(name ${branch_files})
    if(name STREQUAL "gitignore")
        file(COPY_FILE ${BRANCH}/${name} ${TREE}/.gitignore)
    else()
        file(COPY_FILE ${BRANCH}/${name} ${TREE}/${name})
    endif()
endforeach()
execute_process(COMMAND ${CMAKE_COMMAND} -E tar cf ${ZIP} --format=zip
        _Computer games docs
    WORKING_DIRECTORY ${PKG}
    RESULT_VARIABLE rc)
if(rc)
    message(FATAL_ERROR "zipping ${PKG} failed")
endif()
