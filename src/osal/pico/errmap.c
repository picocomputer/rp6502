/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * See errmap.h.
 */

#include "osal/pico/errmap.h"
#include <littlefs/lfs.h>

api_errno lfs_error_to_api(int lfs_err)
{
    switch (lfs_err)
    {
    case LFS_ERR_IO:
    case LFS_ERR_CORRUPT:
    case LFS_ERR_NOATTR:
        return API_EIO;
    case LFS_ERR_NOENT:
    case LFS_ERR_NOTDIR:
        return API_ENOENT;
    case LFS_ERR_ISDIR:
        return API_EACCES;
    case LFS_ERR_EXIST:
    case LFS_ERR_NOTEMPTY:
        return API_EEXIST;
    case LFS_ERR_INVAL:
    case LFS_ERR_NAMETOOLONG:
        return API_EINVAL;
    case LFS_ERR_BADF:
        return API_EBADF;
    case LFS_ERR_FBIG:
    case LFS_ERR_NOSPC:
        return API_ENOSPC;
    case LFS_ERR_NOMEM:
        return API_ENOMEM;
    default:
        return API_EIO;
    }
}
