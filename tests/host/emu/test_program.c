/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/dap/program.h"
#include "core/sys/xram.h"
#include "core/wdc/sram.h"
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
    int n = dwarf_info_locals(di, 0x0900, fb, true, v, 64);
    const dwarf_var_t *s = find(v, n, "s");
    ASSERT_TRUE(s != NULL && s->addr_ok);
    ASSERT_EQ((int)s->addr, 0x9000); /* s is at DW_OP_fbreg +0 */
    const dwarf_var_t *a = find(v, n, "a");
    ASSERT_TRUE(a != NULL && a->addr_ok);
    ASSERT_EQ((int)a->addr, 0x900a); /* a is at DW_OP_fbreg +10 */

    n = dwarf_info_locals(di, 0x0900, fb, false, v, 64);
    const dwarf_var_t *su = find(v, n, "s");
    ASSERT_TRUE(su != NULL);
    ASSERT_FALSE(su->addr_ok);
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
            memcpy(sram + ov->at[i].parts[k].addr, ov->at[i].parts[k].bytes, ov->at[i].parts[k].size);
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

/* catches: an address that means the code of an overlay that is not loaded. */
UTEST(program, an_address_means_what_is_loaded)
{
    ASSERT_TRUE(program_open_beside(TEST_OVERLAYS));
    ASSERT_EQ(program_overlays()->count, 2);
    memset(sram, 0xEE, 0x10000);
    program_look();
    ASSERT_STREQ(function_at(0x4000), "none");
    ASSERT_EQ(line_at(0x4000), 0);
    ASSERT_FALSE(dwarf_frame_has(program_frames(), 0x4000));
    ASSERT_STREQ(function_at(0x0200), "start");

    uint16_t door, bats;
    int in_castle, in_cave;
    program_value_t value;
    char why[128];
    ASSERT_TRUE(program_look_up(PROGRAM_ADDRESS, "door", 4, &value, why, sizeof why));
    door = (uint16_t)value.value, in_castle = value.overlay;
    ASSERT_TRUE(program_look_up(PROGRAM_ADDRESS, "bats", 4, &value, why, sizeof why));
    bats = (uint16_t)value.value, in_cave = value.overlay;
    ASSERT_EQ(door, bats);
    ASSERT_NE(in_castle, in_cave);

    put("castle");
    program_look();
    const int first = line_at(door);
    ASSERT_GT(first, 0);
    ASSERT_STREQ(function_at((uint16_t)(door + 12)), "open_door");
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
