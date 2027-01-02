/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/dap/dbg.h"
#include "core/dap/program.h"
#include "core/sys/xram.h"
#include "core/wdc/sram.h"
#include "host/sokol/cli/place.h"
#include "utest.h"

#include <stdio.h>
#include <string.h>

#ifndef TEST_FIXTURE
#define TEST_FIXTURE "dwtest.elf"
#endif

/* RS0, the soft stack pointer, is the zero-page pair rc0:rc1 at $00:$01, so
 * fake_mem makes RS0 read as $9000. */
static uint8_t fake_mem(uint16_t a)
{
    if (a == 0) return 0x00;
    if (a == 1) return 0x90;
    return 0;
}

static const dwarf_var_t *find(const dwarf_var_t *v, int n, const char *name)
{
    for (int i = 0; i < n; i++)
        if (strcmp(v[i].name, name) == 0)
            return &v[i];
    return NULL;
}

UTEST(dwarf5, info_loads)
{
    ASSERT_TRUE(program_open(TEST_FIXTURE));
    const dwarf_info_t *di = program_info();
    ASSERT_TRUE(di != NULL);
}

UTEST(dwarf5, globals_addrx)
{
    ASSERT_TRUE(program_open(TEST_FIXTURE));
    const dwarf_info_t *di = program_info();
    ASSERT_TRUE(di != NULL);
    int n;
    const dwarf_var_t *g = dwarf_info_globals(di, &n);

    const dwarf_var_t *gi8 = find(g, n, "g_i8");
    ASSERT_TRUE(gi8 != NULL);
    ASSERT_TRUE(gi8->addr_ok);
    ASSERT_EQ((int)gi8->addr, 0x0ca4);
    ASSERT_EQ(dwarf_type_size(gi8->type), 1u);
    ASSERT_EQ(dwarf_type_encoding(gi8->type), DW_ATE_signed_char);

    const dwarf_var_t *gi16 = find(g, n, "g_i16");
    ASSERT_TRUE(gi16 != NULL);
    ASSERT_TRUE(gi16->addr_ok);
    ASSERT_EQ(dwarf_type_size(gi16->type), 2u);
    ASSERT_EQ(dwarf_type_encoding(gi16->type), DW_ATE_signed);

    const dwarf_var_t *gu16 = find(g, n, "g_u16");
    ASSERT_TRUE(gu16 != NULL && gu16->type != NULL);
    ASSERT_EQ(dwarf_type_encoding(gu16->type), DW_ATE_unsigned);

    const dwarf_var_t *grect = find(g, n, "g_rect");
    ASSERT_TRUE(grect != NULL);
    ASSERT_TRUE(grect->addr_ok);
    ASSERT_EQ((int)grect->addr, 0x0cb2);
}

UTEST(dwarf5, array_and_struct)
{
    ASSERT_TRUE(program_open(TEST_FIXTURE));
    const dwarf_info_t *di = program_info();
    ASSERT_TRUE(di != NULL);
    int n;
    const dwarf_var_t *g = dwarf_info_globals(di, &n);

    const dwarf_var_t *msg = find(g, n, "g_msg");
    ASSERT_TRUE(msg != NULL);
    ASSERT_EQ((int)dwarf_type_kind(msg->type), (int)DW_KIND_ARRAY);
    uint32_t count = 0;
    const dtype_t *elem = dwarf_type_element(msg->type, &count);
    ASSERT_EQ(count, 8u);
    ASSERT_EQ(dwarf_type_size(elem), 1u);

    const dwarf_var_t *rect = find(g, n, "g_rect");
    ASSERT_TRUE(rect != NULL);
    ASSERT_EQ((int)dwarf_type_kind(rect->type), (int)DW_KIND_STRUCT);
    ASSERT_EQ(dwarf_type_size(rect->type), 9u);
    ASSERT_EQ(dwarf_type_member_count(rect->type), 4);
    const char *nm;
    uint32_t off;
    const dtype_t *mt;
    ASSERT_TRUE(dwarf_type_member(rect->type, 0, &nm, &off, &mt));
    ASSERT_TRUE(strcmp(nm, "origin") == 0 && off == 0);
    ASSERT_TRUE(dwarf_type_member(rect->type, 3, &nm, &off, &mt));
    ASSERT_TRUE(strcmp(nm, "tag") == 0 && off == 8);
    ASSERT_EQ(dwarf_type_size(mt), 1u);
    ASSERT_STREQ("char [8]", dwarf_type_name(msg->type));
    ASSERT_STREQ("char[8]", dwarf_type_plain(msg->type));
    ASSERT_TRUE(dwarf_type_row(msg->type) == elem);
    ASSERT_FALSE(program_rp6asm());
}

UTEST(dwarf5, enum_values)
{
    ASSERT_TRUE(program_open(TEST_FIXTURE));
    const dwarf_info_t *di = program_info();
    ASSERT_TRUE(di != NULL);
    int n;
    const dwarf_var_t *g = dwarf_info_globals(di, &n);

    const dwarf_var_t *col = find(g, n, "g_color");
    ASSERT_TRUE(col != NULL);
    ASSERT_EQ((int)dwarf_type_kind(col->type), (int)DW_KIND_ENUM);
    const char *e0 = dwarf_type_enum_name(col->type, 0);
    const char *e1 = dwarf_type_enum_name(col->type, 1);
    const char *e7 = dwarf_type_enum_name(col->type, 7);
    ASSERT_TRUE(e0 && strcmp(e0, "RED") == 0);
    ASSERT_TRUE(e1 && strcmp(e1, "GREEN") == 0);
    ASSERT_TRUE(e7 && strcmp(e7, "BLUE") == 0);
    ASSERT_TRUE(dwarf_type_enum_name(col->type, 3) == NULL);
}

UTEST(dwarf5, pointer_type)
{
    ASSERT_TRUE(program_open(TEST_FIXTURE));
    const dwarf_info_t *di = program_info();
    ASSERT_TRUE(di != NULL);
    int n;
    const dwarf_var_t *g = dwarf_info_globals(di, &n);

    const dwarf_var_t *ptr = find(g, n, "g_ptr");
    ASSERT_TRUE(ptr != NULL);
    ASSERT_EQ((int)dwarf_type_kind(ptr->type), (int)DW_KIND_POINTER);
    const dtype_t *pointee = dwarf_type_pointee(ptr->type);
    ASSERT_TRUE(pointee != NULL);
    ASSERT_EQ(dwarf_type_size(pointee), 1u);

    const dwarf_var_t *rectp = find(g, n, "g_rectp");
    ASSERT_TRUE(rectp != NULL);
    ASSERT_EQ((int)dwarf_type_kind(rectp->type), (int)DW_KIND_POINTER);
    ASSERT_EQ((int)dwarf_type_kind(dwarf_type_pointee(rectp->type)), (int)DW_KIND_STRUCT);
}

UTEST(dwarf5, frame_base_and_locals)
{
    ASSERT_TRUE(program_open(TEST_FIXTURE));
    const dwarf_info_t *di = program_info();
    ASSERT_TRUE(di != NULL);
    int32_t offset;
    ASSERT_EQ(dwarf_info_frame_reg(di, 0x0900, &offset), 0); /* 0x0900 is in area */
    ASSERT_EQ(dwarf_info_frame_reg(di, 0x0550, &offset), 15); /* and 0x0550 in sized */
    uint16_t fb = dwarf_info_rs(di, 0, fake_mem);
    ASSERT_EQ((int)fb, 0x9000);

    dwarf_var_t v[64];
    int n = dwarf_info_locals(di, 0x0900, fb, true, NULL, v, 64);
    const dwarf_var_t *s = find(v, n, "s");
    ASSERT_TRUE(s != NULL && s->addr_ok);
    ASSERT_EQ((int)s->addr, 0x9000); /* s is at DW_OP_fbreg +0 */
    const dwarf_var_t *a = find(v, n, "a");
    ASSERT_TRUE(a != NULL && a->addr_ok);
    ASSERT_EQ((int)a->addr, 0x900a); /* a is at DW_OP_fbreg +10 */

    n = dwarf_info_locals(di, 0x0900, fb, false, NULL, v, 64);
    const dwarf_var_t *su = find(v, n, "s");
    ASSERT_TRUE(su != NULL);
    ASSERT_FALSE(su->addr_ok);
}

/* Each byte of this memory is the low byte of its address, so what is read says
 * where it was read. */
static uint8_t own_address(uint16_t a)
{
    return (uint8_t)a;
}

/* Where a function of dwopt.c begins. */
static uint16_t begins_at(const char *name)
{
    program_value_t value = {0};
    char why[96];
    program_look_up(name, strlen(name), &value, why, sizeof why);
    return (uint16_t)value.value;
}

/* catches: a local of an optimized program that is gone for the reader while a
 * register has it, that is read from another register or another range of the
 * program counter than the compiler says, or that is there outside every range;
 * and a constant of the compiler that has no value. The places in the comments
 * are what llvm-dwarfdump --debug-info dwopt.elf says. */
UTEST(dwarf5, optimized_locals)
{
    ASSERT_TRUE(program_open(TEST_OPTIMIZED));
    const dwarf_info_t *di = program_info();
    ASSERT_TRUE(di != NULL);
    /* RSn is RC2n and RC2n+1, so its low byte in own_address is where RC2n is. */
    const uint16_t rc2 = dwarf_info_rs(di, 1, own_address) & 0xFF;
    const uint16_t rc20 = dwarf_info_rs(di, 10, own_address) & 0xFF;
    const uint16_t rc22 = dwarf_info_rs(di, 11, own_address) & 0xFF;
    const uint8_t axy[3] = {0xA1, 0xB2, 0xC3};
    dwarf_var_t v[16];
    uint16_t addr = 0;
    uint8_t b[4];

    /* by_pointer: p is DW_OP_regx RS1 and has no list. */
    int n = dwarf_info_locals(di, begins_at("by_pointer"), 0, false, axy, v, 16);
    const dwarf_var_t *p = find(v, n, "p");
    ASSERT_TRUE(p != NULL && p->addr_ok);
    ASSERT_EQ((int)p->addr, (int)rc2);
    /* The registers of a caller are not known. */
    n = dwarf_info_locals(di, begins_at("by_pointer"), 0, false, NULL, v, 16);
    p = find(v, n, "p");
    ASSERT_TRUE(p != NULL && !p->addr_ok);
    ASSERT_TRUE(dwarf_place_in_caller(&p->place, 0, 2));
    ASSERT_FALSE(dwarf_place_read(&p->place, 0, 2, own_address, b));

    /* locals, from 0x307: l_pt is RC22, RC23, RC20, RC21, a byte each, and
     * l_untouched is DW_OP_lit5, DW_OP_stack_value, DW_OP_piece 2. */
    const uint16_t locals = begins_at("locals");
    n = dwarf_info_locals(di, locals + 0x37, 0, false, axy, v, 16);
    const dwarf_var_t *pt = find(v, n, "l_pt");
    ASSERT_TRUE(pt != NULL && !pt->addr_ok);
    ASSERT_TRUE(dwarf_place_at(&pt->place, 0, 2, &addr));
    ASSERT_EQ((int)addr, (int)rc22);
    ASSERT_TRUE(dwarf_place_at(&pt->place, 2, 2, &addr));
    ASSERT_EQ((int)addr, (int)rc20);
    ASSERT_FALSE(dwarf_place_at(&pt->place, 0, 4, &addr));
    ASSERT_TRUE(dwarf_place_read(&pt->place, 0, 4, own_address, b));
    ASSERT_EQ((int)b[1], (int)rc22 + 1);
    ASSERT_EQ((int)b[2], (int)rc20);
    const dwarf_var_t *untouched = find(v, n, "l_untouched");
    ASSERT_TRUE(untouched != NULL);
    ASSERT_FALSE(dwarf_place_in_caller(&untouched->place, 0, 2));
    ASSERT_TRUE(dwarf_place_read(&untouched->place, 0, 2, own_address, b));
    ASSERT_EQ((int)b[0], 5);
    ASSERT_EQ((int)b[1], 0);
    ASSERT_FALSE(dwarf_place_read(&untouched->place, 2, 2, own_address, b));

    /* From 0x2ff to 0x307 the parameter n is RC22 and Y, and l_pt begins with
     * them. The list of l_untouched begins at 0x2f9, and before it says nothing. */
    n = dwarf_info_locals(di, locals + 0x26, 0, false, axy, v, 16);
    const dwarf_var_t *arg = find(v, n, "n");
    ASSERT_TRUE(arg != NULL && !arg->addr_ok);
    ASSERT_TRUE(dwarf_place_read(&arg->place, 0, 2, own_address, b));
    ASSERT_EQ((int)b[0], (int)rc22);
    ASSERT_EQ((int)b[1], 0xC3);
    n = dwarf_info_locals(di, locals + 0x0c, 0, false, axy, v, 16);
    untouched = find(v, n, "l_untouched");
    ASSERT_TRUE(untouched != NULL);
    ASSERT_EQ(untouched->place.count, 0);

    /* make: x is A and X, and y is DW_AT_const_value 2, in any frame. */
    n = dwarf_info_locals(di, begins_at("make"), 0, false, axy, v, 16);
    const dwarf_var_t *x = find(v, n, "x");
    ASSERT_TRUE(x != NULL && !x->addr_ok);
    ASSERT_TRUE(dwarf_place_read(&x->place, 0, 2, own_address, b));
    ASSERT_EQ((int)b[0], 0xA1);
    ASSERT_EQ((int)b[1], 0xB2);
    n = dwarf_info_locals(di, begins_at("make"), 0, false, NULL, v, 16);
    const dwarf_var_t *y = find(v, n, "y");
    ASSERT_TRUE(y != NULL && !y->addr_ok);
    ASSERT_TRUE(dwarf_place_read(&y->place, 0, 2, own_address, b));
    ASSERT_EQ((int)b[0], 2);
    ASSERT_EQ((int)b[1], 0);

    /* k_limit is a static that the compiler made the constant 7. */
    const dwarf_var_t *g = dwarf_info_globals(di, &n);
    const dwarf_var_t *limit = find(g, n, "k_limit");
    ASSERT_TRUE(limit != NULL && !limit->addr_ok);
    ASSERT_TRUE(dwarf_place_read(&limit->place, 0, 2, own_address, b));
    ASSERT_EQ((int)b[0], 7);
}

UTEST(dwarf5, line_mapping)
{
    ASSERT_TRUE(program_open(TEST_FIXTURE));
    const dwarf_line_t *dl = program_lines();
    ASSERT_TRUE(dl != NULL);

    const char *file = NULL;
    int line = 0;
    ASSERT_TRUE(dwarf_line_addr_to_src(dl, 0x0259, &file, &line));
    ASSERT_TRUE(strstr(file, "dwtest.c") != NULL);
    ASSERT_EQ(line, 110); /* dwtest.c line 110 is main's opening brace */

    const char *fn = dwarf_line_addr_to_func(dl, 0x0900);
    ASSERT_TRUE(fn != NULL && strcmp(fn, "area") == 0);

    uint16_t addr = 0;
    ASSERT_TRUE(dwarf_line_func_addr(dl, "main", &addr, NULL));
    ASSERT_EQ((int)addr, 0x0259);

    int bl = 0;
    ASSERT_TRUE(dwarf_line_src_to_addr(dl, "dwtest.c", 59, &addr, NULL, &bl));
    ASSERT_TRUE(addr >= 0x085a && addr < 0x098e); /* area spans these addresses */
}

/* catches: a breakpoint on a function that stops before its locals are there. */
UTEST(program, a_body_begins_after_the_prologue)
{
    ASSERT_TRUE(program_open(TEST_FIXTURE));
    const uint16_t body = dwarf_line_after_prologue(program_lines(), 0x085a, OVERLAY_NONE);
    ASSERT_GT(body, 0x085a);
    ASSERT_LT(body, 0x0900);
    ASSERT_EQ(dwarf_line_after_prologue(program_lines(), 0x0900, OVERLAY_NONE), 0x0900);
}

static void put(const char *name)
{
    const overlays_t *ov = program_overlays();
    for (int i = 0; i < ov->count; i++)
        for (int k = 0; !strcmp(ov->at[i].name, name) && k < ov->at[i].nparts; k++)
            memcpy((ov->at[i].xram ? (uint8_t *)xram : sram) + ov->at[i].parts[k].addr, ov->at[i].parts[k].bytes,
                   ov->at[i].parts[k].size);
}

static const char *function_at(uint16_t addr)
{
    const char *name = dwarf_line_addr_to_func(program_lines(), addr);
    return name ? name : "none";
}

static int line_at(uint16_t addr)
{
    const char *file;
    int line;
    return dwarf_line_addr_to_src(program_lines(), addr, &file, &line) ? line : 0;
}

/* catches: an address that means the code of an overlay that is not loaded,
 * and bytes that a longer overlay left behind taken for a part of the program. */
UTEST(program, an_address_means_what_is_loaded)
{
    ASSERT_TRUE(program_open_beside(TEST_OVERLAYS));
    const overlays_t *ov = program_overlays();
    ASSERT_EQ(ov->count, 2);
    memset(sram, 0xEE, 0x10000);
    program_look();
    ASSERT_TRUE(overlays_vacant(ov, 0x4000));
    ASSERT_FALSE(overlays_vacant(ov, 0x0200));
    ASSERT_STREQ(function_at(0x4000), "none");
    ASSERT_EQ(line_at(0x4000), 0);
    ASSERT_FALSE(dwarf_frame_has(program_frames(), 0x4000));
    ASSERT_STREQ(function_at(0x0200), "reset");

    uint16_t door, bats;
    int in_castle, in_cave;
    program_value_t value;
    char why[128];
    ASSERT_TRUE(program_look_up("door", 4, &value, why, sizeof why));
    door = (uint16_t)value.value, in_castle = value.overlay;
    ASSERT_TRUE(program_look_up("bats", 4, &value, why, sizeof why));
    bats = (uint16_t)value.value, in_cave = value.overlay;
    ASSERT_EQ(door, bats);
    ASSERT_NE(in_castle, in_cave);

    put("castle");
    program_look();
    const uint16_t castle_last = (uint16_t)(door + ov->at[in_castle].size - 1);
    ASSERT_GT(ov->at[in_castle].size, ov->at[in_cave].size);
    ASSERT_FALSE(overlays_vacant(ov, door));
    ASSERT_FALSE(overlays_vacant(ov, castle_last));
    const int first = line_at(door);
    ASSERT_GT(first, 0);
    ASSERT_STREQ(function_at((uint16_t)(door + 12)), "open_door");
    /* catches: a variable after the code of a routine taken for a routine. */
    program_where_t knock;
    program_where((uint16_t)(door + 20), &knock);
    ASSERT_STREQ("knock", knock.label);
    ASSERT_FALSE(knock.function);
    ASSERT_TRUE(dwarf_frame_has(program_frames(), door));
    /* A line finds its overlay, loaded or not. */
    uint16_t addr;
    int overlay, bound;
    ASSERT_TRUE(dwarf_line_src_to_addr(program_lines(), "overlays.asm", first, &addr, &overlay, &bound));
    ASSERT_EQ(addr, door);
    ASSERT_EQ(overlay, in_castle);
    ASSERT_TRUE(dwarf_line_src_to_addr(program_lines(), "D:\\game\\overlays.asm", first, &addr, &overlay, &bound));
    ASSERT_EQ(addr, door);

    /* Code that changes itself is still what it was. */
    for (int i = 0; i < 8; i++)
        sram[door + 40 + i] ^= 0xFF;
    program_look();
    ASSERT_EQ(line_at(door), first);

    /* The other one comes in while the program runs: the bytes at pc tell. */
    put("cave");
    ASSERT_EQ(line_at(bats), first);
    program_look_at(bats);
    ASSERT_NE(line_at(bats), first);
    ASSERT_NE(line_at(bats), 0);
    /* What the castle left after the end of the cave is of neither. */
    ASSERT_FALSE(overlays_vacant(ov, bats));
    ASSERT_TRUE(overlays_vacant(ov, castle_last));
    program_close();
}

static void copy(const char *from, const char *to)
{
    FILE *in = fopen(from, "rb"), *out = fopen(to, "wb");
    for (int c; in && out && (c = fgetc(in)) != EOF;)
        fputc(c, out);
    if (in)
        fclose(in);
    if (out)
        fclose(out);
}

/* catches: a project that was moved has no sources when the ROM is named
 * without a directory, as it is from the directory it is in. */
UTEST(program, a_moved_source_is_beside_the_elf_file)
{
    remove("program_moved.h");
    copy(TEST_FIXTURE, "program_moved.elf");
    ASSERT_TRUE(program_open("program_moved.elf"));
    /* A file of a directory of the build that is not on this machine. */
    const char *dirs[8];
    const char *dir = NULL;
    for (int i = dwarf_line_dirs(program_lines(), dirs, 8); i-- > 0;)
        if (strcmp(dirs[i], "."))
            dir = dirs[i];
    ASSERT_TRUE(dir != NULL);
    char file[1024], path[1024];
    snprintf(file, sizeof file, "%s/program_moved.h", dir);
    ASSERT_FALSE(program_source(file, path, sizeof path));
    ASSERT_STREQ(file, path);
    copy(TEST_FIXTURE, "program_moved.h");
    ASSERT_TRUE(program_source(file, path, sizeof path));
    FILE *f = fopen(path, "rb");
    ASSERT_TRUE(f != NULL);
    fclose(f);
    program_close();
    remove("program_moved.h");
    remove("program_moved.elf");
}

/* The program in two dialects, with nothing of it in memory. A breakpoint's
 * symbol is an expression of the host, as in the window. */
static bool dialects_open(void)
{
    dbg_places = place_typed;
    memset(sram, 0xEE, 0x10000);
    return program_open_beside(TEST_DIALECTS);
}

static uint16_t address_of(const char *name)
{
    program_value_t value = {0};
    char why[128];
    program_look_up(name, strlen(name), &value, why, sizeof why);
    return (uint16_t)value.value;
}

static void set(const char *name, uint8_t value)
{
    sram[address_of(name)] = value;
}

static bool loaded(const char *name)
{
    const overlays_t *ov = program_overlays();
    program_look();
    return ov->at[overlays_find(ov, name, strlen(name))].loaded;
}

/* catches: an overlay of a dialect that is not in memory is taken for loaded,
 * as its bytes are the same in both dialects, or as it is in a region of XRAM
 * outside of its dialect and its bytes are still there. */
UTEST(overlays, one_inside_another_needs_it)
{
    ASSERT_TRUE(dialects_open());
    put("dialect5.tables");
    set("dialect", 4);
    ASSERT_FALSE(loaded("dialect5.tables"));
    set("dialect", 5);
    ASSERT_TRUE(loaded("dialect5.tables"));
    set("dialect", 0xEE);
    put("dialect5.CHRGETZP");
    ASSERT_FALSE(loaded("dialect5.CHRGETZP"));
    ASSERT_FALSE(loaded("dialect4.CHRGETZP"));
    set("dialect", 4);
    ASSERT_TRUE(loaded("dialect4.CHRGETZP"));
    ASSERT_FALSE(loaded("dialect5.CHRGETZP"));
    set("dialect", 5);
    ASSERT_TRUE(loaded("dialect5.CHRGETZP"));
    ASSERT_FALSE(loaded("dialect4.CHRGETZP"));
    program_close();
}

/* catches: an overlay with sentinel= is told by its bytes, so that one whose code
 * has not arrived yet, or was left in memory, is taken for the other, or is
 * not there while its byte says that it is. */
UTEST(overlays, the_byte_of_loaded_decides)
{
    ASSERT_TRUE(dialects_open());
    /* Also against one that the ROM loads and that still has its bytes. */
    put("boot");
    ASSERT_TRUE(loaded("boot"));
    set("dialect", 5);
    ASSERT_TRUE(loaded("dialect5"));
    ASSERT_FALSE(loaded("boot"));
    put("dialect5.modeA");
    set("dialect5.g_mode", 2);
    ASSERT_TRUE(loaded("dialect5.modeB"));
    ASSERT_FALSE(loaded("dialect5.modeA"));
    set("dialect5.g_mode", 0);
    ASSERT_FALSE(loaded("dialect5.modeA"));
    /* Without a value it is there while the byte is not zero. */
    put("dialect5.sound");
    set("dialect5.snd_in", 0);
    ASSERT_FALSE(loaded("dialect5.sound"));
    set("dialect5.snd_in", 7);
    ASSERT_TRUE(loaded("dialect5.sound"));
    program_close();
}

/* catches: two overlays at one place that one byte tells of are both loaded, or
 * the first always is. */
UTEST(overlays, two_with_one_test_are_told_by_their_bytes)
{
    ASSERT_TRUE(dialects_open());
    set("dialect", 5);
    set("dialect5.snd_in", 1);
    put("dialect5.music");
    ASSERT_TRUE(loaded("dialect5.music"));
    ASSERT_FALSE(loaded("dialect5.sound"));
    put("dialect5.sound");
    ASSERT_TRUE(loaded("dialect5.sound"));
    ASSERT_FALSE(loaded("dialect5.music"));
    program_close();
}

/* catches: an overlay with no sentinel= that is there without most of its bytes,
 * or while the byte of another says that this one has its place, or while its
 * dialect is not there, or that stays gone when its bytes are back; an arrival
 * between two looks that is missed; one whose byte is in XRAM told by the byte
 * of RAM at that address. */
UTEST(overlays, one_with_no_loaded_is_there_while_its_bytes_are)
{
    ASSERT_TRUE(dialects_open());
    const overlays_t *ov = program_overlays();
    ASSERT_FALSE(loaded("boot"));
    put("boot");
    ASSERT_TRUE(loaded("boot"));
    memset(sram + address_of("boot.boot_run"), 0, 6);
    ASSERT_FALSE(loaded("boot"));
    put("boot");
    ASSERT_TRUE(loaded("boot"));

    /* While the byte of the sound says that it has the place, the start-up
     * code is not there, and it is when the byte no longer says so. */
    set("dialect", 5);
    put("dialect5");
    put("dialect5.startup");
    ASSERT_NE(sram[address_of("dialect5.snd_in")], 0);
    ASSERT_FALSE(loaded("dialect5.startup"));
    ASSERT_STREQ(ov->at[overlays_instead(ov, overlays_find(ov, "dialect5.startup", 16))].name, "dialect5.sound");
    set("dialect5.snd_in", 0);
    ASSERT_TRUE(loaded("dialect5.startup"));
    ASSERT_FALSE(loaded("dialect5.sound"));
    set("dialect", 4);
    ASSERT_FALSE(loaded("dialect5.startup"));
    set("dialect", 5);
    ASSERT_TRUE(loaded("dialect5.startup"));

    /* The other dialect and this one again, with no look in between. */
    const overlay_t *dialect5 = &ov->at[overlays_find(ov, "dialect5", 8)];
    const uint32_t arrived = dialect5->arrived;
    const uint16_t dialect = address_of("dialect");
    overlays_wrote(ov, dialect, sram[dialect] = 4);
    overlays_wrote(ov, dialect, sram[dialect] = 5);
    ASSERT_TRUE(loaded("dialect5"));
    ASSERT_GT(dialect5->arrived, arrived);

    /* One that the ROM loads and that has a byte: the byte decides, with its
     * bytes in memory or not. The boot code beside it stays. */
    set("dialect", 0);
    put("boot");
    const overlay_t *hello = &ov->at[overlays_find(ov, "hello", 5)];
    ASSERT_EQ(hello->rom_size, hello->size);
    ASSERT_FALSE(loaded("hello"));
    set("greets", 1);
    ASSERT_TRUE(loaded("hello"));
    ASSERT_TRUE(loaded("boot"));
    put("hello");
    set("greets", 0);
    ASSERT_FALSE(loaded("hello"));
    ASSERT_TRUE(loaded("boot"));

    /* One whose byte is in XRAM: the byte of RAM at that address says nothing. */
    const uint16_t parts = address_of("parts");
    xram[parts] = 0;
    sram[parts] = 1;
    ASSERT_FALSE(loaded("parting"));
    xram[parts] = 1;
    ASSERT_TRUE(loaded("parting"));
    xram[parts] = 0;
    ASSERT_FALSE(loaded("parting"));
    program_close();
}

/* catches: what the program loaded over the room of what the ROM loads taken for
 * gone, when no look came between the two. */
UTEST(overlays, what_the_program_loads_came_after_the_rom)
{
    ASSERT_TRUE(program_open_beside(TEST_STAGES));
    memset(sram, 0xEE, 0x10000);
    put("title");
    put("beyond");
    ASSERT_TRUE(loaded("beyond"));
    ASSERT_FALSE(loaded("title"));
    overlays_restart(program_overlays());
    ASSERT_TRUE(loaded("beyond"));
    program_close();
}

/* catches: the number of bytes that are in memory, of those that the ROM loads
 * and of all, wrong after writes that were reported one by one. */
UTEST(overlays, reported_writes_are_counted)
{
    ASSERT_TRUE(program_open_beside(TEST_STAGES));
    const overlays_t *ov = program_overlays();
    srand(6502);
    memset(sram, 0xEE, 0x10000);
    program_look();
    int counted = 0;
    for (int round = 0; round < 400; round++)
    {
        const overlay_t *o = &ov->at[rand() % ov->count];
        const uint32_t step = 1 + (uint32_t)rand() % 3;
        for (int k = 0; k < o->nparts; k++)
            for (uint32_t n = 0; n < o->parts[k].size; n += step)
            {
                const uint16_t addr = (uint16_t)(o->parts[k].addr + n);
                overlays_wrote(ov, addr, sram[addr] = round % 5 ? o->parts[k].bytes[n] : 0xEE);
            }
        program_look_reported();
        for (int i = 0; i < ov->count; i++)
        {
            uint32_t same[2] = {0, 0};
            o = &ov->at[i];
            if (o->count != OVERLAY_COUNT_EXACT)
                continue;
            for (int k = 0; k < o->nparts; k++)
                for (uint32_t n = 0; n < o->parts[k].size; n++)
                    same[o->parts[k].rom] += sram[o->parts[k].addr + n] == o->parts[k].bytes[n];
            ASSERT_EQ(o->rom_same, same[true]);
            ASSERT_EQ(o->same, same[false] + same[true]);
            counted += same[true] && same[false];
        }
    }
    ASSERT_GT(counted, 0);
    program_close();
}

/* A copy of the program in two dialects with one number of its file another:
 * of the header of a section (in_header), or of its bytes. */
static bool dialects_damaged(const char *section, bool in_header, uint32_t at, uint32_t value)
{
    char path[1024];
    snprintf(path, sizeof path, "%s", TEST_DIALECTS);
    strcpy(strrchr(path, '.'), ".elf");
    elf_image im;
    if (!elf_open(path, &im))
        return false;
    for (int i = 0; i < elf_section_count(&im); i++)
        if (!strcmp(elf_section_name(&im, i), section))
        {
            uint8_t *p = im.buf + (in_header ? im.e_shoff + (uint32_t)i * im.e_shentsize : elf_shdr_u32(&im, i, 16)) + at;
            for (int k = 0; k < 4; k++)
                p[k] = (uint8_t)(value >> (8 * k));
        }
    FILE *f = fopen("program_damaged.elf", "wb");
    const bool written = f && fwrite(im.buf, 1, (size_t)im.size, f) == (size_t)im.size;
    if (f)
        fclose(f);
    elf_close(&im);
    return written;
}

/* catches: a file that was cut, or whose tables do not agree with each other,
 * takes the emulator down when it is opened. */
UTEST(overlays, a_damaged_file_is_opened)
{
    static const struct
    {
        const char *section;
        bool in_header;
        uint32_t at, value;
    } damage[] = {
        {".rp6.overlays", true, 20, 0},                   /* no records, and rows that name overlays */
        {".rp6.overlays", true, 16, 0x7FFFFFF0},          /* records past the end of the file */
        {".rp6.memory", true, 16, 0x7FFFFFF0},            /* and rows */
        {".rp6.overlays", true, 24, 0x00FFFFFF},          /* names in a section that is not there */
        {".rp6.overlays", false, 4, 0x7FFFFFF0},          /* a name past the end of the file */
        {".rp6.overlays", false, 3 * 48 + 8, 0x7FFFFFF0}, /* in an overlay that is not there */
        {".rp6.overlays", false, 48 + 8, 1},              /* in itself */
        {".rp6.overlays", false, 48 + 12, 0x7FFFFFF0},    /* a region in a region that is not there */
        {".rp6.memory", false, 0, 0x00FFFFFF},            /* a section that is not there */
    };
    for (size_t i = 0; i < sizeof damage / sizeof *damage; i++)
    {
        ASSERT_TRUE(dialects_damaged(damage[i].section, damage[i].in_header, damage[i].at, damage[i].value));
        memset(sram, 0xEE, 0x10000);
        ASSERT_TRUE(program_open("program_damaged.elf"));
        program_look();
        program_close();
    }
    remove("program_damaged.elf");
}

static const overlay_region_t *region(const char *name)
{
    const overlays_t *ov = program_overlays();
    for (int i = 0; i < ov->nregions; i++)
        if (!strcmp(ov->regions[i].name, name))
            return &ov->regions[i];
    return NULL;
}

/* catches: one overlay for each region, where a mode, the sound and a group are
 * in one cache together; a region inside a region that is taken for one of the
 * dialect, and the overlays of a region of XRAM that are not looked for there. */
UTEST(overlays, those_that_do_not_meet_are_there_together)
{
    ASSERT_TRUE(dialects_open());
    const overlays_t *ov = program_overlays();
    /* The groups have a region of their own inside the cache. */
    const overlay_region_t *groups = region("dialect5.groups");
    ASSERT_TRUE(groups != NULL && groups->region >= 0);
    ASSERT_STREQ(ov->regions[groups->region].name, "dialect5.frames");
    ASSERT_EQ(region("dialect5.frames")->region, -1);
    ASSERT_STREQ(ov->regions[ov->at[overlays_find(ov, "dialect5.groupA", 15)].region].name, "dialect5.groups");
    ASSERT_STREQ(ov->regions[ov->at[overlays_find(ov, "dialect5.sound", 14)].region].name, "dialect5.frames");
    /* The tables of both dialects take turns in one region of XRAM. */
    const overlay_t *tables = &ov->at[overlays_find(ov, "dialect5.tables", 15)];
    ASSERT_TRUE(region("xr_tab")->xram && tables->xram);
    ASSERT_STREQ(ov->regions[tables->region].name, "xr_tab");
    memset((uint8_t *)xram, 0xEE, 0x10000);
    ASSERT_FALSE(loaded("dialect5.tables"));
    set("dialect", 5);
    set("dialect5.g_mode", 3);
    set("dialect5.snd_in", 1);
    set("dialect5.ov_on", 2);
    put("dialect5.sound");
    ASSERT_TRUE(loaded("dialect5.modeC"));
    ASSERT_TRUE(loaded("dialect5.sound"));
    ASSERT_TRUE(loaded("dialect5.groupB"));
    ASSERT_FALSE(loaded("dialect5.modeA"));
    ASSERT_FALSE(loaded("dialect5.groupA"));
    ASSERT_FALSE(loaded("dialect5.music"));
    put("dialect5.tables");
    ASSERT_TRUE(loaded("dialect5.tables"));
    ASSERT_FALSE(loaded("dialect4.tables"));
    ASSERT_EQ(overlays_instead(ov, overlays_find(ov, "dialect4.tables", 15)), overlays_find(ov, "dialect5.tables", 15));
    /* The dialects take turns, and all that is in the other with it. */
    ASSERT_FALSE(loaded("dialect4"));
    ASSERT_FALSE(loaded("dialect4.modeC"));
    program_close();
}

/* catches: a name of one dialect that means the other's, a name without its
 * dialect that is not found or means the dialect that is not in memory, and an
 * address or a line that leads to the other dialect's segment. */
UTEST(overlays, a_name_is_a_path)
{
    ASSERT_TRUE(dialects_open());
    ASSERT_TRUE(program_rp6asm());
    /* A name that the program has, whole, before a dot, or in an overlay. */
    static const char *const has[] = {"dialect", "dialect5", "dialect5.words", "words", "CODE"};
    for (size_t i = 0; i < sizeof has / sizeof *has; i++)
        ASSERT_TRUE(program_has(has[i], strlen(has[i])));
    static const char *const has_not[] = {"dialec", "dialect6", "mouse", "dialect5.word", "dialect5.words.x"};
    for (size_t i = 0; i < sizeof has_not / sizeof *has_not; i++)
        ASSERT_FALSE(program_has(has_not[i], strlen(has_not[i])));
    const overlays_t *ov = program_overlays();
    program_value_t five, four, bare;
    char why[160];
    ASSERT_TRUE(program_look_up("dialect5.LINNUM", 15, &five, why, sizeof why));
    ASSERT_TRUE(program_look_up("dialect4.LINNUM", 15, &four, why, sizeof why));
    ASSERT_NE(five.value, four.value);
    ASSERT_STREQ(ov->at[five.overlay].name, "dialect5");
    ASSERT_STREQ(ov->at[four.overlay].name, "dialect4");
    ASSERT_FALSE(program_look_up("LINNUM", 6, &bare, why, sizeof why));
    ASSERT_STREQ(why, "symbol 'LINNUM' is ambiguous: dialect5.LINNUM dialect4.LINNUM");
    ASSERT_TRUE(program_look_up("dialect4.DIALECT", 16, &bare, why, sizeof why));
    ASSERT_EQ(bare.value, 4);
    ASSERT_TRUE(bare.define);
    /* A segment, a region and an overlay lead to what is in them, and only to that. */
    static const struct
    {
        const char *in, *name;
    } in[] = {
        {"dialect5.CODE.LINNUM", "dialect5.LINNUM"}, {"dialect5.LINNUM", "dialect5.LINNUM"}, {"dialect4.tables.TABLE.words", "dialect4.words"},
        {"LOADER.reset", "reset"}, {"boot.BOOT.boot_run", "boot.boot_run"}, {"dialect5.CODE.g_mode", NULL}, {"LOADER.LINNUM", NULL},
        {"LOADER.DIALECT", NULL}, {"reset.reset", NULL}, {"LOADER.nope", NULL},
    };
    for (size_t i = 0; i < sizeof in / sizeof *in; i++)
    {
        ASSERT_EQ(program_look_up(in[i].in, strlen(in[i].in), &bare, why, sizeof why), in[i].name != NULL);
        if (!in[i].name)
            continue;
        program_value_t same;
        ASSERT_TRUE(program_look_up(in[i].name, strlen(in[i].name), &same, why, sizeof why));
        ASSERT_TRUE(bare.value == same.value && bare.overlay == same.overlay && bare.xram == same.xram && !bare.made);
    }
    /* catches: a region, which has no section, that is in RAM or in no overlay. */
    ASSERT_TRUE(program_look_up("xr_tab", 6, &bare, why, sizeof why));
    ASSERT_TRUE(bare.made && bare.xram && bare.overlay == OVERLAY_NONE && bare.has_size);
    ASSERT_TRUE(program_look_up("dialect5.zpcode", 15, &bare, why, sizeof why));
    ASSERT_TRUE(bare.made && !bare.xram && bare.value == 0xE7);
    ASSERT_STREQ(ov->at[bare.overlay].name, "dialect5");

    int line, bound, overlay;
    const char *file;
    uint16_t addr;
    for (int d = 4; d <= 5; d++)
    {
        const program_value_t *in = d == 5 ? &five : &four;
        set("dialect", (uint8_t)d);
        put(d == 5 ? "dialect5" : "dialect4");
        ASSERT_TRUE(program_look_up("LINNUM", 6, &bare, why, sizeof why));
        ASSERT_EQ(bare.value, in->value);
        ASSERT_EQ(bare.overlay, in->overlay);
        ASSERT_TRUE(program_look_up("DIALECT", 7, &bare, why, sizeof why));
        ASSERT_EQ(bare.value, d);
        /* A name that only a group has, before the dialect reads the group. */
        ASSERT_TRUE(program_look_up("ov_own", 6, &bare, why, sizeof why));
        ASSERT_STREQ(ov->at[bare.overlay].name, d == 5 ? "dialect5.groupA" : "dialect4.groupA");
        /* Both have a segment CODE, at other addresses. */
        program_where_t w;
        program_where((uint16_t)in->value, &w);
        ASSERT_STREQ(w.section, d == 5 ? "dialect5.CODE" : "dialect4.CODE");
        ASSERT_STREQ(w.label, d == 5 ? "dialect5.LINNUM" : "dialect4.LINNUM");
        ASSERT_EQ(w.overlay, in->overlay);
        program_where(address_of("dialect5.g_mode"), &w);
        ASSERT_STREQ(w.section, d == 5 ? "dialect5.ZEROPAGE" : "dialect4.ZEROPAGE");
        ASSERT_STREQ(w.label, d == 5 ? "dialect5.g_mode" : "dialect4.g_mode");
        /* One line of the source is in both, and means the one in memory. */
        ASSERT_TRUE(dwarf_line_addr_to_src(program_lines(), (uint16_t)in->value, &file, &line));
        ASSERT_TRUE(dwarf_line_src_to_addr(program_lines(), file, line, &addr, &overlay, &bound));
        ASSERT_EQ(addr, in->value);
        ASSERT_EQ(overlay, in->overlay);
        /* And it has a place in each. */
        uint16_t addrs[4];
        int overlays[4];
        ASSERT_EQ(dwarf_line_src_places(program_lines(), file, line, addrs, overlays, 4), 2);
        ASSERT_EQ(addrs[overlays[0] == five.overlay ? 0 : 1], five.value);
        ASSERT_EQ(addrs[overlays[0] == four.overlay ? 0 : 1], four.value);
    }
    /* The name that a byte which tells of an overlay has where the overlay is. */
    const overlay_t *mode = &ov->at[overlays_find(ov, "dialect4.modeA", 14)];
    ASSERT_STREQ(program_name_in(mode->parent, mode->test_addr), "g_mode");
    ASSERT_STREQ(program_name_in(four.overlay, (uint16_t)four.value), "LINNUM");
    /* Where the other dialect is, that address has no name: the boot code's is the boot code's own. */
    ASSERT_TRUE(program_name_in(five.overlay, (uint16_t)four.value) == NULL);
    ASSERT_STREQ(program_name_in(overlays_find(ov, "boot", 4), (uint16_t)four.value), "boot_run");
    program_close();
}

/* catches: a breakpoint on a line that both dialects have stops in one of them
 * alone, and one of its two places stays when the breakpoint is taken away; one
 * of the overlay that stays at the address which its symbol or its line had in
 * the program before; one on a write of a symbol of a dialect that stops while
 * the other dialect is read over the address. */
UTEST(overlays, a_breakpoint_on_a_line_of_two_is_in_both)
{
    ASSERT_TRUE(dialects_open());
    program_value_t five, four;
    char why[160];
    ASSERT_TRUE(program_look_up("dialect5.LINNUM", 15, &five, why, sizeof why));
    ASSERT_TRUE(program_look_up("dialect4.LINNUM", 15, &four, why, sizeof why));
    for (int from_other = 0; from_other < 2; from_other++)
    {
        const dbg_bp_t bp = {.kind = DBG_BP_RUN, .origin = DBG_BP_SOURCE, .enabled = true, .placed = true,
                             .addr = (uint16_t)five.value, .overlay = five.overlay};
        const int id = dbg_bp_add(&bp);
        const int other = dbg_bp_also(id, (uint16_t)four.value, four.overlay);
        set("dialect", 4);
        program_look();
        ASSERT_EQ(dbg_bp_mark((uint16_t)four.value), DBG_MARK_EDITOR);
        ASSERT_EQ(dbg_bp_mark((uint16_t)five.value), DBG_MARK_NONE);
        set("dialect", 5);
        program_look();
        ASSERT_EQ(dbg_bp_mark((uint16_t)five.value), DBG_MARK_EDITOR);
        ASSERT_EQ(dbg_bp_mark((uint16_t)four.value), DBG_MARK_NONE);
        dbg_bp_remove(from_other ? other : id);
        ASSERT_EQ(dbg_bp_count(), 0);
    }

    /* One on a write of a symbol of a dialect counts while that dialect is in,
     * also after the program is opened again. */
    program_value_t on;
    ASSERT_TRUE(program_look_up("dialect5.ov_on", 14, &on, why, sizeof why));
    const int written = dbg_bp_window_access((uint16_t)on.value, on.overlay, 1, false, true, "dialect5.ov_on");
    for (int again = 0; again < 2; again++)
    {
        set("dialect", 4);
        dbg_watch_access((uint16_t)on.value, 1, true);
        ASSERT_FALSE(dbg_at_instruction((uint16_t)four.value, 0xFF, true));
        set("dialect", 5);
        dbg_watch_access((uint16_t)on.value, 1, true);
        ASSERT_TRUE(dbg_at_instruction((uint16_t)five.value, 0xFF, true));
        dbg_continue();
        ASSERT_TRUE(dialects_open());
        ASSERT_EQ(dbg_bp_find(written)->overlay, on.overlay);
    }
    ASSERT_TRUE(dbg_bp_window_remove(written));

    /* The overlay's on that line is in both as well. With one made from a
     * symbol it goes where another program has them, or has no place there,
     * and one made from an address stays. */
    const char *file;
    int line;
    char source[1024];
    ASSERT_TRUE(dwarf_line_src_in(program_lines(), (uint16_t)five.value, five.overlay, &file, &line));
    snprintf(source, sizeof source, "%s", file);
    const int on_line = dbg_bp_window_line(source, line);
    ASSERT_EQ(dbg_bp_count(), 2);
    const uint16_t reset = address_of("reset");
    const int on_symbol = dbg_bp_window_add(DBG_BP_BYTE, reset, OVERLAY_NONE, DBG_BP_EQ, 1, "reset");
    const int on_address = dbg_bp_window_add(DBG_BP_BYTE, reset, OVERLAY_NONE, DBG_BP_EQ, 1, NULL);
    ASSERT_TRUE(program_open_beside(TEST_OVERLAYS));
    ASSERT_NE(address_of("reset"), reset);
    ASSERT_FALSE(dbg_bp_find(on_line)->placed);
    ASSERT_EQ(dbg_bp_count(), 3);
    ASSERT_TRUE(dbg_bp_find(on_symbol)->placed);
    ASSERT_EQ(dbg_bp_find(on_symbol)->addr, address_of("reset"));
    ASSERT_EQ(dbg_bp_find(on_address)->addr, reset);
    ASSERT_TRUE(dialects_open());
    ASSERT_TRUE(dbg_bp_find(on_line)->placed);
    ASSERT_EQ(dbg_bp_count(), 4);
    ASSERT_EQ(dbg_bp_find(on_symbol)->addr, reset);
    set("dialect", 4);
    program_look();
    ASSERT_EQ(dbg_bp_mark((uint16_t)four.value), DBG_MARK_ON);
    ASSERT_TRUE(dbg_bp_window_remove(on_line));
    ASSERT_EQ(dbg_bp_mark((uint16_t)four.value), DBG_MARK_NONE);
    dbg_clear_breakpoints();
    program_close();
}

/* catches: a breakpoint on a symbol that both dialects have is only in the
 * dialect that was loaded when it was made; its row shows the place in the
 * dialect that is gone; its switch leaves the other place on; one on the value
 * of a byte of a dialect stops for the byte that the other dialect has there. */
UTEST(overlays, a_breakpoint_on_a_symbol_of_two_is_in_both)
{
    ASSERT_TRUE(dialects_open());
    program_value_t five, four;
    program_value_t places[4];
    char why[160];
    ASSERT_TRUE(program_look_up("dialect5.LINNUM", 15, &five, why, sizeof why));
    ASSERT_TRUE(program_look_up("dialect4.LINNUM", 15, &four, why, sizeof why));
    /* With neither dialect loaded the name alone is still both places. */
    ASSERT_EQ(program_places("LINNUM", 6, places, 4, why, sizeof why), 2);
    set("dialect", 4);
    ASSERT_EQ(program_places("LINNUM", 6, places, 4, why, sizeof why), 2);
    ASSERT_EQ(places[0].value, four.value);
    ASSERT_EQ(places[0].overlay, four.overlay);
    ASSERT_EQ(places[1].value, five.value);
    ASSERT_EQ(places[1].overlay, five.overlay);
    /* A group of each dialect takes turns with the other's, as the dialects do. */
    ASSERT_EQ(program_places("ov_own", 6, places, 4, why, sizeof why), 2);
    ASSERT_STREQ(program_overlays()->at[places[0].overlay].name, "dialect4.groupA");
    /* catches: a symbol of XRAM that both dialects have is only in the dialect that is loaded. */
    ASSERT_EQ(program_places("words", 5, places, 4, why, sizeof why), 2);
    ASSERT_TRUE(places[0].xram && places[1].xram);
    ASSERT_STREQ(program_overlays()->at[places[0].overlay].name, "dialect4.tables");
    ASSERT_STREQ(program_overlays()->at[places[1].overlay].name, "dialect5.tables");
    ASSERT_EQ(program_places("xr_tab", 6, places, 4, why, sizeof why), 1);
    ASSERT_TRUE(places[0].xram && places[0].value == 0xC400 && places[0].overlay == OVERLAY_NONE);
    /* A path is one place, and so is what is in no overlay. */
    ASSERT_EQ(program_places("dialect5.LINNUM", 15, places, 4, why, sizeof why), 1);
    ASSERT_EQ(places[0].overlay, five.overlay);
    ASSERT_EQ(program_places("reset", 5, places, 4, why, sizeof why), 1);
    ASSERT_EQ(places[0].overlay, OVERLAY_NONE);
    ASSERT_EQ(program_places("no_such", 7, places, 4, why, sizeof why), 0);
    ASSERT_STREQ(why, "symbol 'no_such' is not defined");

    const int run = dbg_bp_window_add(DBG_BP_RUN, (uint16_t)four.value, four.overlay, 0, 0, "LINNUM");
    ASSERT_EQ(dbg_bp_count(), 2);
    for (int again = 0; again < 2; again++)
    {
        set("dialect", 4);
        program_look();
        ASSERT_EQ(dbg_bp_now(dbg_bp_find(run))->addr, four.value);
        ASSERT_EQ(dbg_bp_mark((uint16_t)four.value), DBG_MARK_ON);
        ASSERT_EQ(dbg_bp_mark((uint16_t)five.value), DBG_MARK_NONE);
        set("dialect", 5);
        program_look();
        ASSERT_EQ(dbg_bp_now(dbg_bp_find(run))->addr, five.value);
        ASSERT_EQ(dbg_bp_mark((uint16_t)five.value), DBG_MARK_ON);
        ASSERT_TRUE(dbg_at_instruction((uint16_t)five.value, 0xFF, true));
        dbg_continue();
        ASSERT_TRUE(dbg_bp_window_switch(run, false));
        ASSERT_EQ(dbg_bp_mark((uint16_t)five.value), DBG_MARK_OFF);
        ASSERT_FALSE(dbg_at_instruction((uint16_t)five.value, 0xFF, true));
        ASSERT_TRUE(dbg_bp_window_switch(run, true));
        /* Opened again, it is in both again. */
        ASSERT_TRUE(dialects_open());
        ASSERT_EQ(dbg_bp_count(), 2);
    }
    ASSERT_TRUE(dbg_bp_window_remove(run));
    ASSERT_EQ(dbg_bp_count(), 0);

    /* One on a value is for the byte of its dialect. */
    program_value_t on;
    ASSERT_TRUE(program_look_up("dialect5.ov_on", 14, &on, why, sizeof why));
    const uint16_t idle = address_of("reset");
    sram[on.value] = 0;
    const int byte = dbg_bp_window_add(DBG_BP_BYTE, (uint16_t)on.value, on.overlay, DBG_BP_EQ, 2, "dialect5.ov_on");
    ASSERT_EQ(dbg_bp_count(), 1);
    set("dialect", 4);
    program_look();
    ASSERT_FALSE(dbg_bp_loaded(dbg_bp_now(dbg_bp_find(byte))));
    sram[on.value] = 2;
    ASSERT_FALSE(dbg_at_instruction(idle, 0xFF, true));
    sram[on.value] = 0;
    set("dialect", 5);
    program_look();
    ASSERT_FALSE(dbg_at_instruction(idle, 0xFF, true));
    sram[on.value] = 2;
    ASSERT_TRUE(dbg_at_instruction(idle, 0xFF, true));
    dbg_continue();
    /* A name that both have is in both for a value too. */
    ASSERT_TRUE(dbg_bp_window_remove(byte));
    dbg_bp_window_add(DBG_BP_BYTE, (uint16_t)on.value, on.overlay, DBG_BP_EQ, 2, "ov_on");
    ASSERT_EQ(dbg_bp_count(), 2);
    dbg_clear_breakpoints();
    program_close();
}

UTEST_MAIN()

/* catches: a window that names an address shows another symbol's name, takes
 * the middle of an instruction for the start of a line of source, opens the
 * wrong line of source for where a name is defined, or names a zero-page
 * operand by a constant that has its value */
UTEST(where, names_an_address)
{
    ASSERT_TRUE(program_open(TEST_FIXTURE));
    program_where_t w;
    program_where(0x0ca4, &w);
    ASSERT_STREQ("g_i8", w.label);
    ASSERT_FALSE(w.function);
    ASSERT_TRUE(w.file == NULL);
    ASSERT_EQ(43, w.decl_line); /* dwtest.c line 43 defines g_i8 */
    const char *defined_in = w.decl_file;
    program_where(0x0cb3, &w);
    ASSERT_TRUE(w.label == NULL);
    ASSERT_TRUE(w.decl_file == NULL && w.decl_line == 0);
    ASSERT_STREQ("g_rect", w.base);
    ASSERT_EQ(1u, w.offset);

    /* A register of llvm-mos is a place, and another absolute symbol is a
     * number: RIA_OP_EXIT is $FF. */
    program_where(0x0004, &w);
    ASSERT_STREQ("__rc4", w.label);
    program_where(0x00ff, &w);
    ASSERT_TRUE(w.label == NULL);

    uint16_t main_addr;
    ASSERT_TRUE(dwarf_line_func_addr(program_lines(), "main", &main_addr, NULL));
    program_where(main_addr, &w);
    ASSERT_STREQ("main", w.label);
    ASSERT_TRUE(w.function);
    ASSERT_TRUE(w.starts);
    ASSERT_TRUE(w.file != NULL && w.line > 0);
    ASSERT_TRUE(w.section != NULL);
    ASSERT_EQ(109, w.decl_line); /* dwtest.c line 109 is main's heading */
    /* A file has one name, whether an instruction or a definition leads to it. */
    ASSERT_STREQ(w.file, w.decl_file);
    ASSERT_STREQ(w.file, defined_in);
    program_where((uint16_t)(main_addr + 1), &w);
    ASSERT_TRUE(w.label == NULL);
    ASSERT_STREQ("main", w.base);
    ASSERT_EQ(1u, w.offset);
    ASSERT_FALSE(w.starts);
    program_close();
    program_where(0x0ca4, &w);
    ASSERT_TRUE(w.label == NULL && w.base == NULL && w.file == NULL);
}

/* catches: another name for a place that is shown instead of the one of the source. */
UTEST(overlays, a_place_has_its_own_name)
{
    program_where_t w;
    ASSERT_TRUE(program_open(TEST_SYMBOLS));
    for (int i = 0; i < 32; i++)
        sram[0x4000 + i] = (uint8_t)(0x10 + i); /* the overlay castle */
    program_look();
    program_where(0x4010, &w);
    ASSERT_STREQ(w.label, "castle.wall");
}

/* The section of a memory with a name, or NULL. */
static const dwarf_section_t *section_of(const dwarf_section_t *sections, int n, bool in_xram, const char *name)
{
    for (int i = 0; i < n; i++)
        if (sections[i].xram == in_xram && !strcmp(sections[i].name, name))
            return &sections[i];
    return NULL;
}

/* catches: a segment of XRAM that Memory Segments does not list or lists as
 * RAM, and of two segments with one address, one in each memory, the wrong one
 * named for an address */
UTEST(where, segments_of_xram_are_listed_apart)
{
    ASSERT_TRUE(program_open_beside(TEST_XSEGMENTS));
    dwarf_section_t sections[16];
    const int n = dwarf_line_sections(program_lines(), sections, 16);
    ASSERT_EQ(7, n);
    const dwarf_section_t *code = section_of(sections, n, false, "org_0200");
    const dwarf_section_t *lines = section_of(sections, n, true, "SHADES");
    const dwarf_section_t *sprites = section_of(sections, n, true, "SPRITES");
    const dwarf_section_t *picture = section_of(sections, n, true, "PICTURE");
    ASSERT_TRUE(code && lines && sprites && picture);
    ASSERT_EQ(0x0200, code->addr);
    ASSERT_EQ(5u, code->size);
    ASSERT_EQ(0x0200, lines->addr);
    ASSERT_EQ(4u, lines->size);
    /* A segment with no bytes in the file, and what was added to it from another one. */
    ASSERT_EQ(0x8000, sprites->addr);
    ASSERT_EQ(24u, sprites->size);
    ASSERT_STREQ("none", sprites->init);
    ASSERT_STREQ("rom", code->init);
    ASSERT_STREQ("rom", picture->init);
    ASSERT_TRUE(sprites->region == NULL);
    ASSERT_EQ(0x0000, picture->addr);
    ASSERT_STREQ("video", picture->region);
    ASSERT_TRUE(section_of(sections, n, false, "SPRITES") == NULL);
    ASSERT_TRUE(section_of(sections, n, false, "PICTURE") == NULL);

    program_where_t w;
    program_where(0x0200, &w);
    ASSERT_STREQ("org_0200", w.section);
    ASSERT_STREQ("reset", w.label);
    program_where_xram(0x0200, &w);
    ASSERT_STREQ("SHADES", w.section);
    ASSERT_STREQ("shade", w.label);
    ASSERT_EQ(OVERLAY_NONE, w.overlay);
    ASSERT_TRUE(w.file == NULL && !w.function);
    program_where_xram(0x0202, &w);
    ASSERT_STREQ("SHADES", w.section);
    ASSERT_STREQ("shade", w.base);
    ASSERT_EQ(2u, w.offset);
    program_where(0x0204, &w);
    ASSERT_STREQ("org_0200", w.section);
    ASSERT_STREQ("count", w.base);
    /* The room behind its bytes is a section of its own, and still part of the variable. */
    ASSERT_EQ(0x0204, lines[1].addr);
    ASSERT_STREQ("none", lines[1].init);
    program_where_xram(0x0204, &w);
    ASSERT_STREQ("SHADES", w.section);
    ASSERT_STREQ("shade", w.base);
    ASSERT_EQ(4u, w.offset);
    program_where_xram(0x0208, &w);
    ASSERT_TRUE(w.section == NULL && w.base == NULL && w.label == NULL);

    program_where_xram(0x8010, &w);
    ASSERT_STREQ("SPRITES", w.section);
    ASSERT_STREQ("more", w.label);
    program_where(0x8010, &w);
    ASSERT_TRUE(w.section == NULL && w.label == NULL);
    program_where_xram(0x0001, &w);
    ASSERT_STREQ("PICTURE", w.section);
    ASSERT_STREQ("picture", w.base);
    ASSERT_EQ(1u, w.offset);
    program_where_xram(0x0002, &w);
    ASSERT_TRUE(w.section == NULL && w.base == NULL);
    program_where(0x0001, &w);
    ASSERT_TRUE(w.section == NULL && w.base == NULL);
    program_close();
}

/* catches: a name of two overlays with one address, one in each memory, that is
 * taken for the one in RAM */
UTEST(where, a_name_in_both_memories_is_ambiguous)
{
    program_value_t v;
    char why[128];
    ASSERT_TRUE(program_open_beside(TEST_XSEGMENTS));
    ASSERT_FALSE(program_look_up("lamp", 4, &v, why, sizeof why));
    ASSERT_STREQ("symbol 'lamp' is ambiguous: cellar.lamp attic.lamp", why);
    ASSERT_TRUE(program_look_up("attic.lamp", 10, &v, why, sizeof why));
    ASSERT_TRUE(v.xram && v.value == 0x1000);
    program_close();
}

/* catches: a segment of an overlay in XRAM named while the overlay is away,
 * or the segment of the other dialect named for its address */
UTEST(where, a_segment_of_an_overlay_in_xram)
{
    ASSERT_TRUE(dialects_open());
    const overlays_t *ov = program_overlays();
    dwarf_section_t sections[256];
    const int n = dwarf_line_sections(program_lines(), sections, 256);
    const dwarf_section_t *five = section_of(sections, n, true, "dialect5.tables.TABLE");
    const dwarf_section_t *four = section_of(sections, n, true, "dialect4.tables.TABLE");
    const dwarf_section_t *parts = section_of(sections, n, true, "PARTS");
    ASSERT_TRUE(five && four && parts);
    ASSERT_EQ(five->addr, four->addr);
    ASSERT_STREQ("dialect5.tables", ov->at[five->overlay].name);
    ASSERT_STREQ("xr_tab", five->region);
    ASSERT_EQ(OVERLAY_NONE, parts->overlay);
    /* catches: bytes that the program loads taken for those that the ROM does. */
    ASSERT_STREQ("bytes", five->init);
    ASSERT_STREQ("none", parts->init);
    ASSERT_STREQ("rom", section_of(sections, n, false, "LOADER")->init);
    ASSERT_STREQ("rom", section_of(sections, n, false, "boot.BOOT")->init);
    ASSERT_STREQ("bytes", section_of(sections, n, false, "dialect5.HEADER")->init);
    ASSERT_STREQ("none", section_of(sections, n, false, "dialect5.ZEROPAGE")->init);
    ASSERT_TRUE(section_of(sections, n, false, "dialect5.tables.TABLE") == NULL);

    memset((uint8_t *)xram, 0xEE, 0x10000);
    program_look();
    program_where_t w;
    program_where_xram(0x0000, &w);
    ASSERT_STREQ("PARTS", w.section);
    ASSERT_STREQ("parts", w.label);
    program_where_xram(five->addr, &w);
    ASSERT_TRUE(w.section == NULL);
    set("dialect", 5);
    put("dialect5.tables");
    ASSERT_TRUE(loaded("dialect5.tables"));
    program_where_xram(five->addr, &w);
    ASSERT_STREQ("dialect5.tables.TABLE", w.section);
    ASSERT_STREQ("dialect5.tables", ov->at[w.overlay].name);
    /* RAM has nothing of it at that address. */
    program_where(five->addr, &w);
    ASSERT_TRUE(w.section == NULL || strcmp(w.section, "dialect5.tables.TABLE"));
    set("dialect", 4);
    put("dialect4.tables");
    ASSERT_TRUE(loaded("dialect4.tables"));
    program_where_xram(four->addr, &w);
    ASSERT_STREQ("dialect4.tables.TABLE", w.section);
    program_close();
}
