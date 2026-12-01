/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* A fresh SAVE: volume for the MiSTer bench's .sav, from sav.h's template,
 * which tb_savvol.c reads in C, since FatFs's ff.h and the bench's
 * dirent.h both name a DIR. */

#ifndef _TESTS_HOST_MISTER_TB_SAVVOL_H_
#define _TESTS_HOST_MISTER_TB_SAVVOL_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /* The bytes bytes of v, all zeros, made a file of a fresh volume, as
     * the first write to SAVE: lays it down: the template's sectors that
     * fit in it. */
    void tb_savvol(uint8_t *v, size_t bytes);

#ifdef __cplusplus
}
#endif

#endif /* _TESTS_HOST_MISTER_TB_SAVVOL_H_ */
