/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/api/arg.h"
#include "core/ria/regs.h"
#include <string.h>

/* An offset table followed by the strings it points at: offset[0] through
 * offset[n-1], a terminating pair of zero bytes, then the strings packed with
 * no padding. Each offset is a little-endian uint16 index into arg_buf, and
 * the strings are in ascending offset order, so str[i] always precedes
 * str[i+1].
 *
 * arg's driver row has only its savestate, so no run or stop walk touches
 * this buffer. The offsets are stored little endian whatever the host is, so
 * the savestate carries the bytes as they are. */
static uint8_t arg_buf[XSTACK_SIZE];

#define ARG_SST(X) X(BYTES, arg_buf)
SST_TABLE(arg, ARG_SST)

static uint16_t arg_count(void)
{
    for (uint16_t i = 0; i < XSTACK_SIZE / 2; i++)
        if (arg_buf[i * 2] == 0 && arg_buf[i * 2 + 1] == 0)
            return i;
    return 0;
}

void arg_clear(void)
{
    arg_buf[0] = arg_buf[1] = 0;
}

static uint16_t arg_offset_read(uint16_t i)
{
    return arg_buf[i * 2] | ((uint16_t)arg_buf[i * 2 + 1] << 8);
}

static void arg_offset_write(uint16_t i, uint16_t offset)
{
    arg_buf[i * 2] = offset & 0xFF;
    arg_buf[i * 2 + 1] = offset >> 8;
}

static uint16_t arg_size(void)
{
    uint16_t count = arg_count();
    if (count == 0)
        return 2;
    uint16_t offset = arg_offset_read(count - 1);
    return offset + (uint16_t)strlen((const char *)&arg_buf[offset]) + 1;
}

size_t arg_size_append(size_t size, const char *str)
{
    return size + 2 + strlen(str) + 1;
}

bool arg_append(const char *str)
{
    uint16_t count = arg_count();
    uint16_t old_strings_start = (count + 1) * 2;
    uint16_t old_size = arg_size();
    uint16_t strings_len = old_size - old_strings_start;
    uint16_t new_str_len = (uint16_t)strlen(str) + 1;
    if (arg_size_append(old_size, str) > XSTACK_SIZE)
        return false;
    memmove(&arg_buf[old_strings_start + 2], &arg_buf[old_strings_start], strings_len);
    for (uint16_t i = 0; i < count; i++)
        arg_offset_write(i, arg_offset_read(i) + 2);
    uint16_t new_offset = old_strings_start + 2 + strings_len;
    arg_offset_write(count, new_offset);
    arg_offset_write(count + 1, 0);
    memcpy(&arg_buf[new_offset], str, new_str_len);
    return true;
}

const char *arg_index(uint16_t idx)
{
    if (idx >= arg_count())
        return NULL;
    return (const char *)&arg_buf[arg_offset_read(idx)];
}

bool arg_replace(uint16_t idx, const char *str)
{
    uint16_t count = arg_count();
    if (idx >= count)
        return false;
    uint16_t old_offset = arg_offset_read(idx);
    uint16_t old_len = (uint16_t)strlen((const char *)&arg_buf[old_offset]) + 1;
    uint16_t new_len = (uint16_t)strlen(str) + 1;
    uint16_t old_size = arg_size();
    uint16_t tail_len = old_size - (old_offset + old_len);
    if (new_len != old_len)
    {
        if (new_len > old_len && old_size + (new_len - old_len) > XSTACK_SIZE)
            return false;
        memmove(&arg_buf[old_offset + new_len],
                &arg_buf[old_offset + old_len],
                tail_len);
        for (uint16_t i = 0; i < count; i++)
        {
            uint16_t offset = arg_offset_read(i);
            if (offset >= old_offset + old_len)
            {
                if (new_len > old_len)
                    offset += new_len - old_len;
                else
                    offset -= old_len - new_len;
                arg_offset_write(i, offset);
            }
        }
    }
    memcpy(&arg_buf[old_offset], str, new_len);
    return true;
}

uint16_t arg_push_xstack(void)
{
    uint16_t size = arg_size();
    xstack_ptr = XSTACK_SIZE - size;
    memcpy(&xstack[xstack_ptr], arg_buf, size);
    return size;
}

/* Byte i of the ARGV data on the XSTACK, zero past its end, as a pull from
 * the empty XSTACK reads. */
static uint8_t arg_xstack_at(uint16_t i)
{
    size_t at = xstack_ptr + i;
    return at < XSTACK_SIZE ? xstack[at] : 0;
}

/* The data is checked where it lies on the XSTACK, and argv[0] is read
 * there, so a request refused for what argv[0] names leaves the running
 * program's arguments as they were. regs.c keeps a zero past the XSTACK's
 * end, which ends a last string that leaves out its terminator. */
const char *arg_peek_xstack(uint16_t first_max)
{
    const uint16_t size = (uint16_t)(XSTACK_SIZE - xstack_ptr);
    uint16_t count = 0;
    while (count < XSTACK_SIZE / 2 &&
           (arg_xstack_at(count * 2) || arg_xstack_at(count * 2 + 1)))
        count++;
    uint16_t pos = (count + 1) * 2;
    const uint16_t first = pos;
    bool valid = count && pos < XSTACK_SIZE;
    for (uint16_t i = 0; valid && i < count; i++)
    {
        uint16_t offset = arg_xstack_at(i * 2) | (uint16_t)arg_xstack_at(i * 2 + 1) << 8;
        uint16_t start = pos;
        valid = offset == pos;
        while (pos < XSTACK_SIZE && arg_xstack_at(pos))
            pos++;
        valid = valid && pos < XSTACK_SIZE && (i || pos - start <= first_max);
        pos++;
    }
    // The last string may leave out its terminator.
    valid = valid && (pos == size || pos == size + 1);
    return valid ? (const char *)&xstack[xstack_ptr + first] : NULL;
}

void arg_take_xstack(void)
{
    const uint16_t size = (uint16_t)(XSTACK_SIZE - xstack_ptr);
    memcpy(arg_buf, &xstack[xstack_ptr], size);
    memset(&arg_buf[size], 0, XSTACK_SIZE - size);
    xstack_ptr = XSTACK_SIZE;
}
