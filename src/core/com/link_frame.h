/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The debug link's framing, the same both ways: the bytes the firmware
 * and src/host/pocket/link/pocketlink.py exchange through the link port.
 * The port moves a byte each way on every byte of the other end's clock,
 * whether or not either side has anything to say, so the framing has a
 * fill byte, and it carries channels so the console and other streams
 * share it.
 *
 *   0x00, 0xFF   fill: ignored wherever it appears, an escape's middle
 *                included. A cable on nothing reads 0x00 and an open
 *                line 0xFF.
 *   0xF0 + n     the bytes after it are channel n's, n from 0 to 7.
 *   0xFE         escape: the byte after it, XOR 0x20, is a data byte.
 *   0xF8 - 0xFD  reserved: ignored.
 *   other        a data byte of the current channel.
 *
 * The encoder escapes 0x00 and every byte from 0xF0 up, so any byte
 * passes. No escaped value is from 0xF0 up, so a decoder takes a switch
 * or an escape that follows an escape as itself: an encoder that drops
 * bytes starts again with a switch, and the decoder follows. Each side's
 * decoder starts on channel 0, and each encoder names its channel before
 * its first byte, so a side that restarts is back in step at the other's
 * next switch. An encoder also names its channel again after every
 * LINK_RENAME data bytes, so a switch lost on the way sends no more than
 * that many bytes to the wrong channel.
 *
 * Channels: 0 the console, 1 a developer's own debug output (link.h's
 * LINK_DEBUG), 2 the APF file monitor (link_apf.h), 3 to 7 reserved: a
 * later MIDI stream or debugger. */

#ifndef _HOST_POCKET_SW_LINK_FRAME_H_
#define _HOST_POCKET_SW_LINK_FRAME_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LINK_FILL_LO 0x00u
#define LINK_FILL_HI 0xFFu
#define LINK_CHAN 0xF0u
#define LINK_ESC 0xFEu
#define LINK_ESC_XOR 0x20u
#define LINK_CHANNELS 8u
#define LINK_RENAME 64u

#define LINK_CH_CONSOLE 0u
#define LINK_CH_DEBUG 1u

/* The longest encoding of one data byte: a switch, an escape and the
 * byte. */
#define LINK_FRAME_MAX 3u

typedef struct
{
    uint8_t chan;  /* the channel last named, LINK_CHANNELS for none yet */
    uint8_t since; /* data bytes since it was named */
} link_enc_t;

typedef struct
{
    uint8_t chan;
    bool esc;
} link_dec_t;

/* An encoder that names its channel before its first byte. */
void link_enc_init(link_enc_t *e);

/* The wire bytes for data byte b on channel chan, into out; returns how
 * many. */
size_t link_enc_put(link_enc_t *e, uint8_t chan, uint8_t b,
                    uint8_t out[LINK_FRAME_MAX]);

/* A decoder on channel 0. */
void link_dec_init(link_dec_t *d);

/* One wire byte: true when it completes a data byte, which goes in *b,
 * its channel in *chan. */
bool link_dec_take(link_dec_t *d, uint8_t wire, uint8_t *chan, uint8_t *b);

#endif /* _HOST_POCKET_SW_LINK_FRAME_H_ */
