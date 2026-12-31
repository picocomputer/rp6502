/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "host/sokol/cli/help.h"
#include <ctype.h>
#include <string.h>

static const char help_intro[] =
    "Here you can test and inspect your program. Each line you type is a command or "
    "an expression.\n"
    "\n"
    "Commands do things: run the program, type into it, and check what it did. "
    "This waits for BASIC to be ready, then types a line into it.\n"
    "> wait \"Ok\\r\\n\"\n"
    "> input \"PRINT 6*7\" enter\n"
    "\n"
    "Expressions show you things: memory, registers, and what the program printed. "
    "This shows how many lives are left in a game.\n"
    "> uint8(lives)\n"
    "Use = to change it. This gives you 99 lives.\n"
    "> uint8(lives) = 99\n"
    "\n"
    "Anything in parentheses is an expression. If your program has something called "
    "pause, which is also a command, this shows yours.\n"
    "> (pause)\n"
    "\n"
    "help commands    - List the commands.\n"
    "help expressions - List what you can use in an expression.\n"
    "help word        - More about any word in those lists.\n";

static const char help_commands[] =
    "Commands:\n"
    "help (word)                     - This help, or more about a word.\n"
    "expect expression               - Fail unless it is true.\n"
    "wait expression (within frames) - Run until it is true.\n"
    "run frames                      - Run for that many frames.\n"
    "run to address (within frames)  - Run until the 6502 gets to the address.\n"
    "call address (a) (x) (y)        - Run a routine until it returns.\n"
    "pause                           - Pause the program.\n"
    "continue                        - Continue the program after a pause.\n"
    "input \"text\"|key ...            - Type into the console.\n"
    "peek memory                     - Read memory the way the 6502 does.\n"
    "poke memory value               - Write memory the way the 6502 does.\n"
    "load \"rom\"                      - Load a ROM and start it.\n"
    "start                           - Start the program again.\n"
    "stop                            - Stop the program.\n"
    "state save|load \"file\"          - Save or load the whole machine.\n"
    "screenshot \"file.png\"           - Save the picture.\n"
    "wav \"file.wav\" frames           - Run and record the sound.\n"
    "profile start                   - Start counting instructions.\n"
    "profile stop \"file.json\"        - Stop, and save the counts.\n";

static const char help_expressions[] =
    "Expressions:\n"
    "name                            - A name in your program, such as lives.\n"
    "uint8(address)                  - Memory. 8 to 64 bits, uint or int.\n"
    "uint8(address, count)           - Memory, as a list.\n"
    "xram.uint8(address)             - Extended RAM.\n"
    "stdout stderr console           - What the program printed.\n"
    "clipboard                       - The text on the clipboard.\n"
    "status                          - The 6502 registers, exit code, and more.\n"
    "keyboard                        - The keys that are down.\n"
    "pad[0]                          - A gamepad, from pad[0] to pad[3].\n"
    "mouse                           - The mouse.\n"
    "tablet                          - The pointer and touch.\n"
    "crc(value)                      - The CRC-32 of anything.\n"
    "\n"
    "Expressions are the same as in Python: + - * // % for math, == != < > to "
    "compare, and, or, not, and in. Text goes in double quotes, a list in [ ], and "
    "hex is $FF. A character in single quotes is its number.\n"
    "> uint8(lives) * 2 + 1\n"
    "> \"error\" in stdout\n"
    "Use [ ] to take one part of a list or text.\n"
    "> stdout[-20:]\n"
    "Use = to change memory, a register, or a device. Also += and the others.\n"
    "> uint8(lives) += 1\n";

/* The words of a topic have a space before and after each. */
static const struct
{
    const char *words, *text;
} help_topics[] = {
    {" help ", help_intro},
    {" commands command ", help_commands},
    {" expressions expression values operators ", help_expressions},
    {" expect ",
     "expect expression\n"
     "Expect fails unless the expression is true right now. Expressions are the "
     "same as in Python.\n"
     "> expect uint8(lives) == 3\n"
     "> expect uint8(board, 3) == [1, 2, 0]\n"
     "> expect \"error\" not in stderr\n"
     "Text by itself is looked for in stdout.\n"
     "> expect \"Ready\"\n"},
    {" wait within ",
     "wait expression (within frames)\n"
     "Wait runs the program until the expression is true. It checks once every "
     "frame, and there are 60 frames in a second. It fails after 600 frames, "
     "which is 10 seconds, unless you use within to change that.\n"
     "> wait uint8(lives) == 0\n"
     "> wait uint8(lives) == 0 within 60\n"
     "Text by itself is looked for in stdout. Each wait looks for new text, after "
     "what the last one found.\n"
     "> wait \"Ready\"\n"
     "> wait \"login:\" in console\n"},
    {" run to ",
     "run frames\n"
     "Run runs the program for a number of frames. There are 60 frames in a "
     "second.\n"
     "> run 60\n"
     "run to address (within frames)\n"
     "Run to stops at the instruction at an address, before it runs.\n"
     "> run to main\n"},
    {" call ",
     "call address (a) (x) (y)\n"
     "Call runs one routine of your program until it returns. You can put numbers "
     "in A, X, and Y first. Use status to see what it left in the registers.\n"
     "> call double 21\n"
     "> status.a\n"
     "The program then continues with the registers it had before.\n"},
    {" pause continue ",
     "Pause and continue do the same as the buttons in your editor. While the "
     "program is paused you can look at anything, change it, or use run to go "
     "forward a few frames at a time.\n"},
    {" input ",
     "input \"text\"|key ... (within frames)\n"
     "Input types into the console. Text goes in quotes. Keys are written by name, "
     "with +ctrl, +shift, or +alt after them. Use help keyboard for the names.\n"
     "> input \"PRINT 6*7\" enter\n"
     "> input up up enter\n"
     "> input c+ctrl\n"
     "Use eof to end stdin.\n"
     "> input eof\n"
     "This does not hold a key down for a game. Use keyboard for that.\n"},
    {" peek poke ",
     "peek memory\n"
     "poke memory value\n"
     "Peek and poke use memory the way the 6502 does, so the RIA and VIA registers "
     "do what they do for a program. Peeking RX takes a character from the "
     "console, and poking TX sends one.\n"
     "> peek uint8($FFE2)\n"
     "> poke uint8($FFE1) 'A'\n"
     "Nothing else does this. You can look at a register without setting it off.\n"
     "> uint8($FFE2)\n"},
    {" load start stop ",
     "Stop ends the program. Start runs it again from its beginning, without "
     "loading it again, so memory is as the program left it. Load loads a ROM and "
     "starts it. Stop the program before you load another.\n"
     "> stop\n"
     "> load \"adventure.rp6502\"\n"},
    {" state save ",
     "State saves the whole machine to a file, and loads it back later. Everything "
     "continues from where it was.\n"
     "> state save \"level2.state\"\n"
     "> state load \"level2.state\"\n"},
    {" screenshot ",
     "Screenshot saves the picture as a PNG file.\n"
     "> screenshot \"title.png\"\n"
     "To check a picture without a file, use its CRC.\n"
     "> crc(screenshot)\n"},
    {" wav ",
     "Wav runs the program for a number of frames and saves the sound. There are 60 "
     "frames in a second.\n"
     "> wav \"jump.wav\" 60\n"},
    {" profile ",
     "Profile shows where your program spends its time. After you start it, every "
     "instruction is counted. The file has how often each one ran, its cycles, and "
     "its line in your source.\n"
     "> profile start\n"
     "> run 600\n"
     "> profile stop \"game.json\"\n"},
    {" name names address define sizeof countof ",
     "A name in your program is an address. Type it by itself to see everything "
     "that is known about it.\n"
     "> lives\n"
     "If the type is not known, use uint8 and the others to say what it is.\n"
     "> uint8(lives)\n"
     "Use a dot for the members of a struct.\n"
     "> uint16(player.x)\n"
     "sizeof(name) is the size in bytes. countof(name) is how many an array has.\n"},
    {" uint8 uint16 uint24 uint32 uint40 uint48 uint56 uint64"
     " int8 int16 int24 int32 int40 int48 int56 int64 xram ",
     "These read a number from memory. The name has the size in bits: 8, 16, 24, 32, "
     "40, 48, 56, or 64. Use int for numbers that can be negative.\n"
     "> uint8(lives)\n"
     "> int16($0200)\n"
     "Add a count to get a list.\n"
     "> uint16(scores, 8)\n"
     "Use xram for extended RAM.\n"
     "> xram.uint8(tiles, 32)\n"
     "Change memory with =\n"
     "> uint8(lives) = 99\n"
     "> uint8(board) = [1, 2, 0]\n"},
    {" stdout stderr console ",
     "Stdout and stderr are what the program printed. Console is everything on the "
     "terminal, including what you type. Typing the name shows the text and clears "
     "it.\n"
     "> stdout\n"
     "You can look at part of it, which does not clear it.\n"
     "> stdout[-20:]\n"
     "To clear it without looking:\n"
     "> stdout = \"\"\n"},
    {" clipboard ",
     "This is the clipboard that the program uses.\n"
     "> clipboard\n"
     "> clipboard = \"hello\"\n"},
    {" status ",
     "Status shows everything, or one thing at a time.\n"
     "> status\n"
     "> status.pc\n"
     "pc a x y sp p   - The 6502 registers. You can change these.\n"
     "running         - True while the program runs.\n"
     "exit            - The exit code, after the program exits.\n"
     "rom             - The path of the ROM.\n"
     "seed            - The seed for random numbers. You can change this.\n"
     "memseed memfill - What memory was filled with at the start.\n"
     "op busy         - The RIA registers OP and BUSY.\n"},
    {" keyboard ",
     "Keyboard holds keys down, for a program that reads the keyboard directly. Use "
     "1 to press a key and 0 to release it. To type text, use input.\n"
     "> keyboard.space = 1\n"
     "> keyboard.space = 0\n"
     "A digit must be in quotes, and any other key can be.\n"
     "> keyboard[\"1\"] = 1\n"
     "a-z f1-f12\n"
     "enter escape backspace tab space\n"
     "up down left right home end pageup pagedown insert delete\n"
     "lshift rshift lctrl rctrl lalt ralt lsuper rsuper\n"
     "minus equal leftbracket rightbracket backslash semicolon apostrophe grave "
     "comma period slash\n"
     "capslock numlock scrolllock printscreen pause menu\n"
     "kp0-kp9 kpenter kpadd kpsubtract kpmultiply kpdivide kpdecimal kpequal\n"
     "caps num scroll are the lock lights.\n"},
    {" pad gamepad ",
     "There are four gamepads, pad[0] to pad[3]. Connect one before you use it.\n"
     "> pad[0].connected = 1\n"
     "> pad[0].start = 1\n"
     "> pad[0].lx = -128\n"
     "up down left right a b c x y z\n"
     "l1 r1 l2 r2 l3 r3 select start home\n"
     "lx ly rx ry - The sticks, -128 to 127.\n"
     "lt rt       - The triggers, 0 to 255.\n"
     "type        - \"western\", \"eastern\", or \"playstation\".\n"
     "sticks      - 1 if it has sticks.\n"},
    {" mouse ",
     "A mouse only knows how far it moved, so add to x and y.\n"
     "> mouse.x += 10\n"
     "> mouse.left = 1\n"
     "x y wheel pan\n"
     "left right middle back forward\n"},
    {" tablet ",
     "The tablet is a pointer that has a position on the canvas.\n"
     "> tablet.x = 120\n"
     "> tablet.left = 1\n"
     "Use touch for fingers. Each one is [x, y].\n"
     "> tablet.touch = [[10, 20], [30, 40]]\n"
     "x y wheel pan\n"
     "left right middle back forward\n"
     "hover - 0 takes the pointer away.\n"},
    {" crc ",
     "CRC makes one number out of anything, so you can tell if it changed.\n"
     "> crc(screenshot)\n"
     "> crc(stdout)\n"
     "> crc(uint8(level, 256))\n"},
};

const char *help_about(const char *text)
{
    text += strspn(text, " \t\r\n");
    size_t len = 0;
    while (isalnum((unsigned char)text[len]) || text[len] == '_')
        len++;
    if (!*text)
        return help_intro;
    for (size_t i = 0; len && i < sizeof help_topics / sizeof *help_topics; i++)
        for (const char *s = help_topics[i].words; (s = strchr(s, ' ')) != NULL; s++)
            if (!strncmp(s + 1, text, len) && s[1 + len] == ' ')
                return help_topics[i].text;
    return NULL;
}

void help_print(FILE *out)
{
    fputs(help_intro, out);
    for (size_t i = 1; i < sizeof help_topics / sizeof *help_topics; i++)
        fprintf(out, "\n%s", help_topics[i].text);
}
