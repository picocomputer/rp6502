/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "tb_savvol.h"

#include "osal/fat/sav.h"

#include <string.h>

void tb_savvol(uint8_t *v, size_t bytes)
{
    for (uint8_t i = 0; i < sav_template_count; i++)
    {
        const sav_sector_t *t = &sav_template[i];
        size_t at = (size_t)t->lba * SAV_SECTOR_SIZE;
        if (at + t->len <= bytes)
            memcpy(v + at, t->data, t->len);
    }
}
