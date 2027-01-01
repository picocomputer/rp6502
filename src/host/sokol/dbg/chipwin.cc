/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The CPU, VIA and RIA windows of the debug overlay: the drawing of a chip
 * with its pins as the last cycle of the bus left them, and beside it what
 * the chip holds. They have no job (sched.h): they read the chips as they
 * are drawn.
 */

#include "imgui.h"

#include "host/sokol/dbg/code.h"
#include "host/sokol/dbg/look.h"

extern "C"
{
#include "core/ria/regs.h"
#include "core/ria/ria.h"
#include "core/str/oem.h"
#include "core/sys/sys.h"
#include "core/wdc/cpu.h"
#include "core/wdc/phi2.h"
#include "core/wdc/sram.h"
#include "core/wdc/via.h"
}

#include "chips/chips/m6522.h"
#include "chips/chips/w65c02.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

/* A pin of a drawing. The slots count down the left side from the top, and
 * then down the right side. */
struct Pin
{
    const char *name;
    int slot;
    uint64_t mask; /* of the chip's pins, lit when any of it is set */
};

struct Chip
{
    const char *name;
    int slots; /* of both sides */
    const Pin *pins;
    int count;
};

static const Pin g_pins_6502[] = {
    {"D0", 0, W65C02_D0},    {"D1", 1, W65C02_D1},    {"D2", 2, W65C02_D2},    {"D3", 3, W65C02_D3},
    {"D4", 4, W65C02_D4},    {"D5", 5, W65C02_D5},    {"D6", 6, W65C02_D6},    {"D7", 7, W65C02_D7},
    {"RW", 9, W65C02_RW},    {"SYNC", 10, W65C02_SYNC}, {"RDY", 11, W65C02_RDY}, {"IRQ", 12, W65C02_IRQ},
    {"NMI", 13, W65C02_NMI}, {"RES", 14, W65C02_RES},
    {"A0", 16, W65C02_A0},   {"A1", 17, W65C02_A1},   {"A2", 18, W65C02_A2},   {"A3", 19, W65C02_A3},
    {"A4", 20, W65C02_A4},   {"A5", 21, W65C02_A5},   {"A6", 22, W65C02_A6},   {"A7", 23, W65C02_A7},
    {"A8", 24, W65C02_A8},   {"A9", 25, W65C02_A9},   {"A10", 26, W65C02_A10}, {"A11", 27, W65C02_A11},
    {"A12", 28, W65C02_A12}, {"A13", 29, W65C02_A13}, {"A14", 30, W65C02_A14}, {"A15", 31, W65C02_A15},
};
static const Chip g_chip_6502 = {"6502", 32, g_pins_6502, IM_ARRAYSIZE(g_pins_6502)};

static const Pin g_pins_6522[] = {
    {"D0", 0, M6522_D0},     {"D1", 1, M6522_D1},     {"D2", 2, M6522_D2},     {"D3", 3, M6522_D3},
    {"D4", 4, M6522_D4},     {"D5", 5, M6522_D5},     {"D6", 6, M6522_D6},     {"D7", 7, M6522_D7},
    {"RS0", 9, M6522_RS0},   {"RS1", 10, M6522_RS1},  {"RS2", 11, M6522_RS2},  {"RS3", 12, M6522_RS3},
    {"RW", 14, M6522_RW},    {"CS1", 15, M6522_CS1},  {"CS2", 16, M6522_CS2},  {"IRQ", 17, M6522_IRQ},
    {"PA0", 20, M6522_PA0},  {"PA1", 21, M6522_PA1},  {"PA2", 22, M6522_PA2},  {"PA3", 23, M6522_PA3},
    {"PA4", 24, M6522_PA4},  {"PA5", 25, M6522_PA5},  {"PA6", 26, M6522_PA6},  {"PA7", 27, M6522_PA7},
    {"PB0", 28, M6522_PB0},  {"PB1", 29, M6522_PB1},  {"PB2", 30, M6522_PB2},  {"PB3", 31, M6522_PB3},
    {"PB4", 32, M6522_PB4},  {"PB5", 33, M6522_PB5},  {"PB6", 34, M6522_PB6},  {"PB7", 35, M6522_PB7},
};
static const Chip g_chip_6522 = {"6522", 40, g_pins_6522, IM_ARRAYSIZE(g_pins_6522)};

/* Five address lines select a register within the RIA's 32-byte window. A5
 * through A15 are decoded off-chip into CS, so they never reach the RIA. */
static const Pin g_pins_ria[] = {
    {"D0", 0, RIA_PIN_D0 << 0},  {"D1", 1, RIA_PIN_D0 << 1},  {"D2", 2, RIA_PIN_D0 << 2},
    {"D3", 3, RIA_PIN_D0 << 3},  {"D4", 4, RIA_PIN_D0 << 4},  {"D5", 5, RIA_PIN_D0 << 5},
    {"D6", 6, RIA_PIN_D0 << 6},  {"D7", 7, RIA_PIN_D0 << 7},  {"RW", 9, RIA_PIN_RW},
    {"IRQ", 10, RIA_PIN_IRQ},    {"RES", 11, RIA_PIN_RES},    {"CS", 12, RIA_PIN_CS},
    {"A0", 13, RIA_PIN_A0 << 0}, {"A1", 14, RIA_PIN_A0 << 1}, {"A2", 15, RIA_PIN_A0 << 2},
    {"A3", 16, RIA_PIN_A0 << 3}, {"A4", 17, RIA_PIN_A0 << 4},
};
static const Chip g_chip_ria = {"RIA", 26, g_pins_ria, IM_ARRAYSIZE(g_pins_ria)};

/* The drawing of a chip, in a pane at the left of the window that is as wide
 * as the drawing: the names of the pins, the pins and the body between them.
 * The pins are as far apart as the height of the pane lets them be, and never
 * nearer than a line of text, below which the pane scrolls. */
static void chip_pane(const char *id, const Chip &chip, uint64_t state)
{
    const ImGuiStyle &style = ImGui::GetStyle();
    const float em = ImGui::GetFontSize();
    const int rows = chip.slots - chip.slots / 2;
    const float box = std::floor(em * 0.75f), gap = std::floor(em * 0.3f);
    float names[2] = {0.0f, 0.0f}; /* the widest on the left and on the right */
    for (int i = 0; i < chip.count; i++)
    {
        float &widest = names[chip.pins[i].slot >= rows];
        widest = std::max(widest, ImGui::CalcTextSize(chip.pins[i].name).x);
    }
    const ImVec2 title = ImGui::CalcTextSize(chip.name);
    const float body = std::floor(std::max(title.x + em, em * 4.0f));
    const float width = names[0] + gap + box + body + box + gap + names[1];
    const bool scrolls = ImGui::GetContentRegionAvail().y - 2.0f * style.WindowPadding.y < (float)rows * em;
    ImGui::BeginChild(id, ImVec2(width + 2.0f * style.WindowPadding.x + (scrolls ? style.ScrollbarSize : 0.0f), 0.0f),
                      ImGuiChildFlags_Borders);

    const float pitch = std::max(em, std::floor(ImGui::GetContentRegionAvail().y / (float)rows));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float left = std::floor(at.x + names[0] + gap + box), right = left + body;
    const float bottom = at.y + (float)rows * pitch;
    const ImU32 line = ImGui::GetColorU32(ImGuiCol_Text);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRect(ImVec2(left, at.y), ImVec2(right, bottom), line);
    dl->AddText(ImVec2(std::floor((left + right - title.x) * 0.5f), std::floor((at.y + bottom - title.y) * 0.5f)), line,
                chip.name);
    for (int i = 0; i < chip.count; i++)
    {
        const Pin &pin = chip.pins[i];
        const bool on_right = pin.slot >= rows;
        const float y = std::floor(at.y + ((float)(on_right ? pin.slot - rows : pin.slot) + 0.5f) * pitch - box * 0.5f);
        const float x = on_right ? right : left - box;
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + box, y + box), look(state & pin.mask ? LOOK_PIN_ON : LOOK_PIN_OFF));
        dl->AddRect(ImVec2(x, y), ImVec2(x + box, y + box), line);
        const ImVec2 size = ImGui::CalcTextSize(pin.name);
        dl->AddText(ImVec2(on_right ? x + box + gap : x - gap - size.x, std::floor(y + (box - size.y) * 0.5f)), line,
                    pin.name);
    }
    ImGui::Dummy(ImVec2(width, (float)rows * pitch));
    ImGui::EndChild();
}

/* A window with the drawing of a chip, and the pane beside it begun. False
 * when nothing of the window is seen, and nothing is to be ended then. */
static bool begin(const char *title, bool *open, float ems_wide, float ems_high, const Chip &chip, uint64_t state)
{
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * ems_wide, em * ems_high), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, open))
    {
        ImGui::End();
        return false;
    }
    chip_pane("##chip", chip, state);
    ImGui::SameLine();
    ImGui::BeginChild("##state", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
    return true;
}

static void end(void)
{
    ImGui::EndChild();
    ImGui::End();
}

void chipwin_cpu_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    const w65c02_t *cpu = (const w65c02_t *)cpu_chip();
    if (!begin(title, open, 34.0f, 21.0f, g_chip_6502, cpu->PINS))
        return;
    ImGui::Text("A:  $%02X", cpu->A);
    ImGui::Text("X:  $%02X", cpu->X);
    ImGui::Text("Y:  $%02X", cpu->Y);
    ImGui::Text("S:  $%04X", 0x100 | cpu->S);
    /* The flags from bit 7 down, each lit when it is set. */
    ImVec4 clear = look_vec4(LOOK_DIM_TEXT);
    clear.w *= 0.5f;
    ImGui::TextUnformatted("P:  ");
    for (int i = 0; i < 8; i++)
    {
        const char flag[2] = {"NV-BDIZC"[i], 0};
        ImGui::SameLine(0.0f, 0.0f);
        if (cpu->P & (0x80 >> i))
            ImGui::TextUnformatted(flag);
        else
            ImGui::TextColored(clear, "%s", flag);
    }
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::Text(" %02X", cpu->P);
    char where[256];
    code_where(cpu->PC, where, sizeof where);
    ImGui::Text("PC: %s", where);
    end();
}

/* A byte in binary, and in hex beside it. */
static void bits(const char *label, uint8_t value)
{
    char text[9];
    for (int i = 0; i < 8; i++)
        text[i] = value & (0x80 >> i) ? '1' : '0';
    text[8] = 0;
    ImGui::Text("%s%s (%02X)", label, text, value);
}

static const char *on_off(bool on) { return on ? "ON " : "OFF"; }

static void via_port(const char *name, const m6522_port_t &port)
{
    char label[16];
    std::snprintf(label, sizeof label, "%s DDR:  ", name);
    bits(label, port.ddr);
    std::snprintf(label, sizeof label, "%s Inp:  ", name);
    bits(label, port.inpr);
    std::snprintf(label, sizeof label, "%s Out:  ", name);
    bits(label, port.outr);
    std::snprintf(label, sizeof label, "%s Pins: ", name);
    bits(label, port.pins);
    ImGui::Text("%s C1:   in=%s, out=%s", name, on_off(port.c1_in), on_off(port.c1_out));
    ImGui::Text("%s C2:   in=%s, out=%s", name, on_off(port.c2_in), on_off(port.c2_out));
}

static void via_timer(const char *name, const m6522_timer_t &timer)
{
    ImGui::Text("%s Count: %04X", name, timer.counter);
    ImGui::Text("%s Latch: %04X", name, timer.latch);
    ImGui::Text("%s Out:   %s", name, timer.t_out ? "ON" : "OFF");
    ImGui::Text("%s Bit:   %s", name, timer.t_bit ? "ON" : "OFF");
}

/* What the three bits of the PCR make of CA2 or CB2. */
static const char *via_c2(unsigned bits)
{
    static const char *const does[8] = {
        "In, IRQ on Falling", "In, Indep IRQ on Falling", "In, IRQ on Rising", "In, Indep IRQ on Rising",
        "Handshake Out",      "Pulse Out",                "Manual Out, Low",   "Manual Out, High",
    };
    return does[bits & 7];
}

void chipwin_via_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    const m6522_t *via = (const m6522_t *)via_chip();
    if (!begin(title, open, 40.0f, 30.0f, g_chip_6522, via->pins))
        return;
    if (ImGui::CollapsingHeader("Registers", ImGuiTreeNodeFlags_DefaultOpen))
    {
        const unsigned at = VIA_MMAP_LO;
        ImGui::Text("RB I/O   ($%04X): %02X/%02X", at + 0, via->pb.inpr, via->pb.outr);
        ImGui::Text("RA I/O   ($%04X): %02X/%02X", at + 1, via->pa.inpr, via->pa.outr);
        ImGui::Text("DDRB     ($%04X): %02X", at + 2, via->pb.ddr);
        ImGui::Text("DDRA     ($%04X): %02X", at + 3, via->pa.ddr);
        ImGui::Text("T1CL     ($%04X): %02X", at + 4, via->t1.counter & 0xFF);
        ImGui::Text("T1CH     ($%04X): %02X", at + 5, via->t1.counter >> 8 & 0xFF);
        ImGui::Text("T1LL     ($%04X): %02X", at + 6, via->t1.latch & 0xFF);
        ImGui::Text("T1LH     ($%04X): %02X", at + 7, via->t1.latch >> 8 & 0xFF);
        ImGui::Text("T2CL C/L ($%04X): %02X/%02X", at + 8, via->t2.counter & 0xFF, via->t2.latch & 0xFF);
        ImGui::Text("T2CH C/L ($%04X): %02X/%02X", at + 9, via->t2.counter >> 8 & 0xFF, via->t2.latch >> 8 & 0xFF);
        ImGui::Text("SR       ($%04X): ??", at + 10);
        ImGui::Text("ACR      ($%04X): %02X", at + 11, via->acr);
        ImGui::Text("PCR      ($%04X): %02X", at + 12, via->pcr);
        ImGui::Text("IFR      ($%04X): %02X", at + 13, via->intr.ifr);
        ImGui::Text("IER      ($%04X): %02X", at + 14, via->intr.ier);
        ImGui::Text("RA_N I/O ($%04X): %02X/%02X", at + 15, via->pa.inpr, via->pa.outr);
    }
    if (ImGui::CollapsingHeader("Ports", ImGuiTreeNodeFlags_DefaultOpen))
    {
        via_port("PA", via->pa);
        ImGui::Separator();
        via_port("PB", via->pb);
    }
    if (ImGui::CollapsingHeader("Counters", ImGuiTreeNodeFlags_DefaultOpen))
    {
        via_timer("T1", via->t1);
        ImGui::Separator();
        via_timer("T2", via->t2);
    }
    if (ImGui::CollapsingHeader("Control & Interrupts", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Text("ACR: %02X", via->acr);
        ImGui::Text("  PA Latch:      %s", M6522_ACR_PA_LATCH_ENABLE(via) ? "Enabled" : "Disabled");
        ImGui::Text("  PB Latch:      %s", M6522_ACR_PB_LATCH_ENABLE(via) ? "Enabled" : "Disabled");
        const char *shift = "??";
        if (M6522_ACR_SR_DISABLED(via))
            shift = "Disabled";
        else if (M6522_ACR_SI_T2_CONTROL(via))
            shift = "In by T2 Ctrl";
        else if (M6522_ACR_SI_O2_CONTROL(via))
            shift = "In by Clock";
        else if (M6522_ACR_SI_EXT_CONTROL(via))
            shift = "In by Pulse";
        else if (M6522_ACR_SO_T2_RATE(via))
            shift = "Out by T2 Rate";
        else if (M6522_ACR_SO_T2_CONTROL(via))
            shift = "Out by T2 Ctrl";
        else if (M6522_ACR_SO_O2_CONTROL(via))
            shift = "Out by Clock";
        else if (M6522_ACR_SO_EXT_CONTROL(via))
            shift = "Out by Pulse";
        ImGui::Text("  Shift Control: %s", shift);
        ImGui::Text("  T2 Control:    %s", M6522_ACR_T2_COUNT_PB6(via) ? "PB6 Pulses" : "One Shot");
        ImGui::Text("  T1 Mode:       %s", M6522_ACR_T1_CONTINUOUS(via) ? "Continuous" : "One Shot");
        ImGui::Text("  T1 set PB7:    %s", M6522_ACR_T1_SET_PB7(via) ? "Enabled" : "Disabled");
        ImGui::Text("PCR: %02X", via->pcr);
        ImGui::Text("  CA1 Ctrl: %s", M6522_PCR_CA1_LOW_TO_HIGH(via) ? "IRQ on Rising" : "IRQ on Falling");
        ImGui::Text("  CA2 Ctrl: %s", via_c2(via->pcr >> 1));
        ImGui::Text("  CB1 Ctrl: %s", M6522_PCR_CB1_LOW_TO_HIGH(via) ? "IRQ on Rising" : "IRQ on Falling");
        ImGui::Text("  CB2 Ctrl: %s", via_c2(via->pcr >> 5));
        ImGui::Text("IFR/IER: %02X/%02X", via->intr.ifr, via->intr.ier);
        static const struct
        {
            const char *name;
            uint8_t mask;
        } sources[] = {
            {"CA2:", M6522_IRQ_CA2}, {"CA1:", M6522_IRQ_CA1}, {"SR: ", M6522_IRQ_SR}, {"CB2:", M6522_IRQ_CB2},
            {"CB1:", M6522_IRQ_CB1}, {"T2: ", M6522_IRQ_T2},  {"T1: ", M6522_IRQ_T1},
        };
        for (const auto &source : sources)
            ImGui::Text("  %s %s (%s)", source.name, on_off(via->intr.ifr & source.mask),
                        via->intr.ier & source.mask ? "Enabled" : "Disabled");
        ImGui::Text("  ANY: %s", on_off(via->intr.ifr & M6522_IRQ_ANY));
    }
    end();
}

/* The RIA's registers, $FFE0 to $FFFF. A width of 2 is a little-endian
 * 16-bit pair. */
static const struct
{
    uint16_t addr;
    const char *name;
    uint8_t width;
} g_ria_regs[] = {
    {0xFFE0, "READY", 1}, {0xFFE1, "TX", 1},    {0xFFE2, "RX", 1},     {0xFFE3, "VSYNC", 1}, {0xFFE4, "RW0", 1},
    {0xFFE5, "STEP0", 1}, {0xFFE6, "ADDR0", 2}, {0xFFE8, "RW1", 1},    {0xFFE9, "STEP1", 1}, {0xFFEA, "ADDR1", 2},
    {0xFFEC, "XSTACK", 1}, {0xFFED, "ERRNO", 2}, {0xFFEF, "OP", 1},    {0xFFF0, "IRQ", 1},   {0xFFF1, "SPIN", 1},
    {0xFFF2, "BUSY", 1},  {0xFFF3, "LDA", 1},   {0xFFF4, "A", 1},      {0xFFF5, "LDX", 1},   {0xFFF6, "X", 1},
    {0xFFF7, "RTS", 1},   {0xFFF8, "SREG", 2},  {0xFFFA, "NMIB", 2},   {0xFFFC, "RESB", 2},  {0xFFFE, "IRQB", 2},
};

void chipwin_ria_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    /* ria_tick writes every pin except RES, which the RIA has no input for,
     * so RES is lit while no program is running. A pause of the debugger's
     * does not light it. */
    uint64_t pins = ((const ria_t *)ria_chip())->PINS;
    if (!sys_running())
        pins |= RIA_PIN_RES;
    if (!begin(title, open, 40.0f, 32.0f, g_chip_ria, pins))
        return;
    /* Three values that no register has. The xstack grows down from
     * XSTACK_SIZE, so it is empty when the pointer is $200. */
    if (ImGui::CollapsingHeader("Status", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Text("XSTACK SP:    $%03X", (unsigned)xstack_ptr);
        ImGui::Text("CODE PAGE:    %u", (unsigned)oem_get_code_page_run());
        ImGui::Text("PHI2:         %u kHz", (unsigned)phi2_get_khz_run());
    }
    if (ImGui::CollapsingHeader("Registers", ImGuiTreeNodeFlags_DefaultOpen))
    {
        for (const auto &reg : g_ria_regs)
        {
            /* The vectors are in regs[] too, which is where the CPU reads
             * them from. */
            const uint8_t value = regs[reg.addr & 0x1F];
            if (reg.width == 2)
            {
                ImGui::Text("%-6s ($%04X): $%04X", reg.name, reg.addr, value | regs[(reg.addr + 1) & 0x1F] << 8);
                continue;
            }
            ImGui::Text("%-6s ($%04X): $%02X", reg.name, reg.addr, value);
            char set[24] = "";
            if (reg.addr == 0xFFE0)
                std::snprintf(set, sizeof set, "%s%s", value & 0x80 ? "TX " : "", value & 0x40 ? "RX" : "");
            else if (reg.addr == 0xFFF0)
                std::snprintf(set, sizeof set, "%s%s%s", value & 0x80 ? "VSYNC " : "", value & 0x40 ? "SIGINT " : "",
                              value & 0x20 ? "OP" : "");
            else if (reg.addr == 0xFFF2 && value & 0x80)
                std::snprintf(set, sizeof set, "BUSY");
            if (set[0])
            {
                ImGui::SameLine();
                ImGui::TextDisabled("%s", set);
            }
        }
    }
    end();
}
