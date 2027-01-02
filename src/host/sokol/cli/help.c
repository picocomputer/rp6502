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
    "> val(lives)\n"
    "Use = to change it. This gives you 99 lives.\n"
    "> val(lives) = 99\n"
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
    "pause                           - Pause the program, in your editor.\n"
    "continue                        - Continue the program after a pause.\n"
    "input \"text\"|key ...            - Type into the console.\n"
    "peek address(, class)           - Read memory the way the 6502 does.\n"
    "poke address value              - Write memory the way the 6502 does.\n"
    "load \"rom\"                      - Load a ROM and start it.\n"
    "start                           - Start the program again.\n"
    "stop                            - Stop the program.\n"
    "state save|load \"file\"          - Save or load the whole machine.\n"
    "screenshot \"file.png\"           - Save the picture.\n"
    "wav \"file.wav\" frames           - Run and record the sound.\n"
    "profile start                   - Start counting instructions.\n"
    "profile stop \"file.txt\"         - Stop, and save the counts.\n";

static const char help_expressions[] =
    "Expressions:\n"
    "name                            - A name in your program, such as lives.\n"
    "val(name)                       - What is in memory there.\n"
    "val(address, class)             - What is in memory at any address.\n"
    "sizeof(name)                    - Its size in bytes.\n"
    "uint8 int16                     - Classes: 8 to 64 bits, uint or int.\n"
    "XRAM                            - Where extended RAM begins.\n"
    "stdout stderr console           - What the program printed.\n"
    "clipboard                       - The text on the clipboard.\n"
    "status                          - The 6502 registers, exit code, and more.\n"
    "keyboard                        - The keys that are down.\n"
    "gamepad[0]                      - A gamepad, from gamepad[0] to gamepad[3].\n"
    "mouse                           - The mouse.\n"
    "tablet                          - The pointer and touch.\n"
    "len(value)                      - The length of an array, a list, or text.\n"
    "hex(number)                     - The number in hex, as text.\n"
    "crc(value)                      - The CRC-32 of anything.\n"
    "\n"
    "Expressions are the same as in Python: + - * // % for math, == != < > to "
    "compare, and, or, not, in, and is None. Text goes in double quotes, a list in [ ], and "
    "a tuple in ( ). Some things are as in assembly: $FF is hex, %1010 is binary, and "
    "< and > in front of an address are its low and its high byte. A character in single "
    "quotes is its number.\n"
    "> val(lives) * 2 + 1\n"
    "> \"error\" in stdout\n"
    "Use [ ] to take one part of a list or text.\n"
    "> stdout[-20:]\n"
    "Use = to change memory, a register, or a device. Also += and the others.\n"
    "> val(lives) += 1\n";

/* The words of a topic have a space before and after each. */
static const struct
{
    const char *words, *text;
} help_topics[] = {
    {" help ", help_intro},
    {" commands command ", help_commands},
    {" expressions expression values operators ", help_expressions},
    {" expect ",
     "Usage:\n"
     "  expect <expression>\n"
     "\n"
     "Fails unless the expression is true right now.\n"
     "\n"
     "  <expression>      The same as in Python. Text by itself is looked for\n"
     "                    in stdout, after the text that was found last.\n"
     "\n"
     "Examples:\n"
     "  expect val(lives) == 3\n"
     "  expect val(board) == [1, 2, 0]\n"
     "  expect \"Ready\"\n"
     "  expect \"error\" not in stderr\n"},
    {" wait within ",
     "Usage:\n"
     "  wait <expression> (within <frames>)\n"
     "\n"
     "Runs the program until the expression is true. It is checked at once, and then after every frame. There are 60 frames in a second. In your editor, the program is paused at the end.\n"
     "\n"
     "  <expression>      The same as in Python. Text by itself is looked for\n"
     "                    in stdout, after the text that was found last.\n"
     "  within <frames>   Fail after this many frames. The default is 600.\n"
     "\n"
     "Examples:\n"
     "  wait \"Ready\"\n"
     "  wait \"login:\" in console\n"
     "  wait val(lives) == 0 within 60\n"},
    {" run to ",
     "Usage:\n"
     "  run <frames>\n"
     "  run to <address> (within <frames>)\n"
     "\n"
     "Runs the program for a number of frames, or until it gets to an address. In your editor, the program is paused at the end.\n"
     "\n"
     "  <frames>          There are 60 frames in a second.\n"
     "  <address>         A symbol such as main, or a number such as $0200.\n"
     "                    The program stops before this instruction runs.\n"
     "  within <frames>   Fail after this many frames. The default is 600.\n"
     "\n"
     "Examples:\n"
     "  run 60\n"
     "  run to main\n"
     "  run to $0300 within 120\n"},
    {" call ",
     "Usage:\n"
     "  call <address> (<a>) (<x>) (<y>) (within <frames>)\n"
     "\n"
     "Runs a routine of the program until it returns. Then status has what it left in the registers. The program continues with the registers it had before. In your editor, the program is paused at the end.\n"
     "\n"
     "  <address>         A symbol such as double, or a number such as $0300.\n"
     "  <a> <x> <y>       Numbers for the registers A, X, and Y.\n"
     "  within <frames>   Fail after this many frames. The default is 600.\n"
     "\n"
     "Examples:\n"
     "  call double 21\n"
     "  status.a\n"},
    {" pause continue ",
     "Usage:\n"
     "  pause\n"
     "  continue\n"
     "\n"
     "Pauses the program, and continues it, as the buttons in your editor do. Scripts do not have these two.\n"
     "\n"
     "Examples:\n"
     "  pause\n"
     "  run 1\n"
     "  continue\n"},
    {" input eof ",
     "Usage:\n"
     "  input \"<text>\"|<key> ... (within <frames>)\n"
     "\n"
     "Types into the console. To hold a key down for a game, use keyboard.\n"
     "\n"
     "  <text>            What to type, in quotes.\n"
     "  <key>             A key that types something, by its name in help keyboard.\n"
     "                    It can have +ctrl, +shift, +alt, or +cmd after it.\n"
     "                    eof ends stdin.\n"
     "  within <frames>   Fail if it is not all typed after this many frames. The\n"
     "                    default is 600.\n"
     "\n"
     "Examples:\n"
     "  input \"PRINT 6*7\" enter\n"
     "  input up up enter\n"
     "  input c+ctrl\n"},
    {" peek poke ",
     "Usage:\n"
     "  peek <address>(, <class>)\n"
     "  poke <address> <value>\n"
     "\n"
     "Reads and writes memory the way the 6502 does, so the RIA and VIA registers do what they do for a program. Nothing else here triggers a register.\n"
     "\n"
     "  <address>         A symbol such as lives, or a number such as $FFE2. Its\n"
     "                    class says how many bytes it is. Without one it is uint8.\n"
     "  <class>           Another class, such as uint16 or uint8 * 4.\n"
     "  <value>           What the class takes. A list goes to one element after the\n"
     "                    other.\n"
     "\n"
     "Examples:\n"
     "  peek $FFE2                # takes a character from RX\n"
     "  poke $FFE1 'A'            # sends a character to TX\n"
     "  peek $FFE6, uint16\n"
     "  poke XRAM+$1000 5\n"},
    {" load start stop ",
     "Usage:\n"
     "  load \"<rom>\"\n"
     "  start\n"
     "  stop\n"
     "\n"
     "Loads, starts, and stops programs. The program must be stopped before load.\n"
     "\n"
     "  load              Reads a ROM and starts it.\n"
     "  start             Starts the program from its beginning, with memory as it\n"
     "                    is. It does nothing while the program runs.\n"
     "  stop              Stops the program.\n"
     "  <rom>             The path of the ROM.\n"
     "\n"
     "Examples:\n"
     "  stop\n"
     "  load \"adventure.rp6502\"\n"},
    {" state save ",
     "Usage:\n"
     "  state save \"<file>\"\n"
     "  state load \"<file>\"\n"
     "\n"
     "Saves the whole machine to a file, or loads it. The program continues from where it was. A state can't be saved while the program has a file open for writing.\n"
     "\n"
     "  <file>            The path of the file.\n"
     "\n"
     "Examples:\n"
     "  state save \"level2.state\"\n"
     "  state load \"level2.state\"\n"},
    {" screenshot ",
     "Usage:\n"
     "  screenshot \"<file>\"\n"
     "\n"
     "Saves the picture as a PNG file. In an expression, crc(screenshot) is the CRC-32 of the picture.\n"
     "\n"
     "  <file>            The path of the file.\n"
     "\n"
     "Examples:\n"
     "  screenshot \"title.png\"\n"
     "  crc(screenshot)\n"},
    {" wav ",
     "Usage:\n"
     "  wav \"<file>\" <frames>\n"
     "\n"
     "Runs the program for a number of frames and saves the sound as a WAV file. In your editor, the program is paused at the end.\n"
     "\n"
     "  <file>            The path of the file.\n"
     "  <frames>          There are 60 frames in a second.\n"
     "\n"
     "Examples:\n"
     "  wav \"jump.wav\" 60\n"},
    {" profile ",
     "Usage:\n"
     "  profile start\n"
     "  profile stop \"<file>\"\n"
     "\n"
     "Counts the instructions that run between start and stop, and saves the counts as a list that Python reads: how often each instruction ran, its cycles, and its line in your source.\n"
     "\n"
     "  <file>            The path of the file.\n"
     "\n"
     "Examples:\n"
     "  profile start\n"
     "  run 600\n"
     "  profile stop \"game.txt\"\n"},
    {" name names symbol symbols address addresses val sizeof RAM XRAM ",
     "A symbol of your program is an address, and it knows what is there. By itself on a line, it shows its declaration, with its value and its address.\n"
     "\n"
     "  <name>               The address, or the number of a constant.\n"
     "  <name>.<field>       The address of a field of a structure.\n"
     "  <name>[<index>]      The address of an element of an array. The first is\n"
     "                       [0]. [-1] is the last.\n"
     "  <segment>.<name>     A name in a segment, a region, or an overlay.\n"
     "  <name> + 1           An address in the same memory.\n"
     "  XRAM+$1000           An address in extended RAM. RAM is the other memory.\n"
     "  val(<address>)       What is in memory there: a number, a list for an\n"
     "                       array, and a tuple for a structure.\n"
     "  val(<address>, <class>)\n"
     "                       The same for what has no class, or for another one.\n"
     "  sizeof(<address>)    The size in bytes, also of a class.\n"
     "  len(<address>)       The number of elements in an array.\n"
     "\n"
     "In the parentheses, and where a command takes an address, a name that is also a word here, such as mouse, is the one of your program.\n"
     "\n"
     "Examples:\n"
     "  lives\n"
     "  val(lives)\n"
     "  val(lives) = 99\n"
     "  val(scores) = [10, 20, 30]\n"
     "  val(balls[2].speed) += 1\n"
     "  val($0200, uint16)\n"
     "  val(XRAM+$FF00, uint8 * 32)\n"},
    {" class classes uint8 uint16 uint24 uint32 uint40 uint48 uint56 uint64"
     " int8 int16 int24 int32 int40 int48 int56 int64 ",
     "A class says what is at an address. These are the numbers, with their size in bits: 8, 16, 24, 32, 40, 48, 56, or 64. The ones that begin with int can be negative. The structures of your program are classes too.\n"
     "\n"
     "  <class> * <count>    So many of them, one after the other.\n"
     "  <class>(<value>)     A value of the class. It fails when it does not fit.\n"
     "  <class>(<a>, <b>)    The same for a structure, with each field.\n"
     "  <class>([<a>, <b>])  Several of them, as a list.\n"
     "  <class>.<field>      Where the field begins in a structure.\n"
     "\n"
     "Examples:\n"
     "  val($0200, int16)\n"
     "  val(tiles, uint8 * 32)\n"
     "  sizeof(uint16 * 4)\n"
     "  uint8(200)\n"},
    {" stdout stderr console ",
     "What the program printed. By itself on a line, it shows the text and clears it. When wait or expect finds a text, everything up to the end of that text is cleared.\n"
     "\n"
     "  stdout            The standard output of the program.\n"
     "  stderr            The standard error of the program.\n"
     "  console           Everything on the terminal, also what you type.\n"
     "\n"
     "Examples:\n"
     "  stdout\n"
     "  stdout[-20:]              # shows the end, and clears nothing\n"
     "  stdout = \"\"               # clears it\n"},
    {" clipboard ",
     "The text on the clipboard that the program uses.\n"
     "\n"
     "Examples:\n"
     "  clipboard\n"
     "  clipboard = \"hello\"\n"},
    {" status ",
     "The state of the machine. You can change the 6502 registers and the seed.\n"
     "\n"
     "  pc a x y sp p     The 6502 registers.\n"
     "  op busy           The RIA registers OP and BUSY.\n"
     "  running           True while the program runs.\n"
     "  exit              The exit code, after the program exits.\n"
     "  rom               The path of the ROM.\n"
     "  seed              The seed for random numbers.\n"
     "  memseed memfill   What memory was filled with at the start.\n"
     "\n"
     "Examples:\n"
     "  status\n"
     "  status.pc\n"
     "  status.a = 5\n"},
    {" keyboard ",
     "The keys that are down, for a program that reads the keyboard directly. 1 holds a key down and 0 releases it. To type text, use input.\n"
     "\n"
     "  a-z f1-f12\n"
     "  0-9               Written as keyboard[\"0\"] to keyboard[\"9\"].\n"
     "  enter escape backspace tab space\n"
     "  up down left right home end pageup pagedown insert delete\n"
     "  minus equal leftbracket rightbracket backslash semicolon apostrophe grave\n"
     "  comma period slash\n"
     "  lshift rshift lctrl rctrl lalt ralt lsuper rsuper\n"
     "  capslock numlock scrolllock printscreen pause menu\n"
     "  kp0-kp9 kpenter kpadd kpsubtract kpmultiply kpdivide kpdecimal kpequal\n"
     "  caps num scroll   The lock lights.\n"
     "\n"
     "Examples:\n"
     "  keyboard\n"
     "  keyboard.space = 1\n"
     "  keyboard.space = 0\n"
     "  keyboard[\"1\"] = 1\n"},
    {" gamepad ",
     "The gamepads, gamepad[0] to gamepad[3]. Connect one before you use it. A button is 1 while it is down.\n"
     "\n"
     "  connected         1 connects the gamepad, and 0 disconnects it.\n"
     "  type              \"western\", \"eastern\", or \"playstation\".\n"
     "  sticks            True if it has sticks.\n"
     "  up down left right\n"
     "  a b c x y z l1 r1 l2 r2 l3 r3 select start home\n"
     "  lx ly rx ry       The sticks, -128 to 127.\n"
     "  lt rt             The triggers, 0 to 255.\n"
     "\n"
     "Examples:\n"
     "  gamepad[0].connected = 1\n"
     "  gamepad[0].start = 1\n"
     "  gamepad[0].lx = -128\n"},
    {" mouse ",
     "The mouse. It reports how far it moved, so add to x and y. A button is 1 while it is down.\n"
     "\n"
     "  x y wheel pan     How far each has moved since the start.\n"
     "  left right middle back forward\n"
     "\n"
     "Examples:\n"
     "  mouse.x += 10\n"
     "  mouse.left = 1\n"},
    {" tablet ",
     "A pointer that has a position on the canvas, and touch. A button is 1 while it is down.\n"
     "\n"
     "  x y               The position.\n"
     "  wheel pan         How far each has moved since the start.\n"
     "  left right middle back forward\n"
     "  hover             0 takes the pointer away.\n"
     "  touch             A list of fingers, each [x, y].\n"
     "\n"
     "Examples:\n"
     "  tablet.x = 120\n"
     "  tablet.left = 1\n"
     "  tablet.touch = [[10, 20], [30, 40]]\n"},
    {" crc ",
     "The CRC-32 of anything, a number that tells you if it changed.\n"
     "\n"
     "  crc(<value>)      Text, what is in memory, or a list of bytes.\n"
     "  crc(screenshot)   The picture.\n"
     "\n"
     "Examples:\n"
     "  crc(screenshot)\n"
     "  crc(stdout)\n"
     "  crc(val(level))\n"},
    {" len ",
     "How long something is.\n"
     "\n"
     "  len(<name>)       The number of elements in an array of your program.\n"
     "  len(<value>)      The number of values in a list or a tuple, or of\n"
     "                    characters in text.\n"
     "\n"
     "Examples:\n"
     "  len(scores)\n"
     "  len(stdout)\n"},
    {" hex ",
     "A number in hex, as text.\n"
     "\n"
     "Examples:\n"
     "  hex(255)\n"
     "  hex(lives)\n"},
};

const char *help_about(const char *text)
{
    text += strspn(text, " \t\r\n");
    if (!*text)
        return help_intro;
    size_t len = 0;
    while (isalnum((unsigned char)text[len]) || text[len] == '_')
        len++;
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
