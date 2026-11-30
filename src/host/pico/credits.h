/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_PICO_CREDITS_H_
#define _HOST_PICO_CREDITS_H_

#include "machine.h"

/* The credits and third-party notices of the RP6502-PICO: what the
 * RP6502-RIA, RP6502-RIA-W and RP6502-VGA firmware contain, and under what
 * licence. The monitor's HELP ABOUT and HELP CREDITS show them. Kept by hand:
 * a new library from elsewhere comes with a line here.
 *
 * The monitor wraps responses to the terminal, so each paragraph is one line.
 * A BEL byte is not printed; it marks the column wrapped lines indent to. */

static const char HOST_IN_FLASH PICO_CREDITS[] =
    "Picocomputer 6502 - credits\n"
    "https://picocomputer.github.io/\n"
    "\n"
    "         RP6502 - \aRumbledethumps, BSD-3-Clause\n"
    "    Pi Pico SDK - \aRaspberry Pi, BSD-3-Clause\n"
    " Pico scanvideo - \aRaspberry Pi, BSD-3-Clause\n"
    "    Tiny printf - \aMarco Paland, MIT\n"
    "        TinyUSB - \aHa Thach, MIT\n"
    "          FatFs - \aChaN, LicenseRef-FatFs\n"
    "       littlefs - \aThe littlefs authors, BSD-3-Clause\n"
#ifdef RP6502_RIA_W
    "   CYW43 driver - \aGeorge Robotics, LicenseRef-CYW43\n"
    "        BTstack - \aBlueKitchen, LicenseRef-BTstack\n"
    "           lwIP - \aAdam Dunkels, BSD-3-Clause\n"
#endif
    "         newlib - \aRed Hat and others, BSD-3-Clause\n"
    "         libgcc - \aGNU Project, "
    "GPL-3.0-or-later WITH GCC-exception-3.1\n"
    "\n"
    "With thanks to nukeykt (YM3812-LLE), Klaus Dormann (6502 functional "
    "tests) and Tom Harte (SingleStepTests).\n"
    "\n"
    "License texts: https://spdx.org/licenses/\n";

#endif /* _HOST_PICO_CREDITS_H_ */
