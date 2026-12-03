#include "hw_pit_kbd.h"
#include "dos_runtime.h"
#include "hal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------------------
 * 8253 PIT (1,193,182 Hz base clock)
 * --------------------------------------------------------------------------- */
#define PIT_CLOCK_HZ 1193182.0

typedef struct {
    uint16_t reload;
    uint16_t latch;
    uint8_t mode;
    uint8_t rw_mode;
    bool write_hi;
    bool read_hi;
    bool latched;
} PitChannel;

static PitChannel g_pit[3];
static double g_pit0_accum = 0.0;
static uint64_t g_last_pit_us = 0;
static int g_pit_pending_irqs = 0;
static uint32_t g_bios_ticks = 0;

/* ---------------------------------------------------------------------------
 * 8042 Keyboard Controller + BIOS INT 16h ring buffer
 * --------------------------------------------------------------------------- */
#define KBD_Q_SIZE 64
static uint8_t g_scancode_q[KBD_Q_SIZE];
static int g_sc_head = 0, g_sc_tail = 0;
static uint8_t g_last_scancode = 0;
static uint8_t g_port61 = 0;

static uint16_t g_bios_key_q[32];
static int g_bk_head = 0, g_bk_tail = 0;

void pit_kbd_init(void) {
    memset(g_pit, 0, sizeof(g_pit));
    g_pit[0].reload = 0; /* 65536 = 18.2065 Hz */
    g_pit[2].reload = 1000;
    g_pit0_accum = 0.0;
    g_last_pit_us = 0;
    g_pit_pending_irqs = 0;
    g_bios_ticks = 0;

    g_sc_head = g_sc_tail = 0;
    g_last_scancode = 0;
    g_port61 = 0;
    g_bk_head = g_bk_tail = 0;
}

uint16_t pit_get_ch2_divisor(void) {
    return g_pit[2].reload;
}

uint32_t pit_get_bios_ticks(void) {
    return g_bios_ticks;
}

uint8_t pit_io_in8(uint16_t port) {
    if (port >= 0x40 && port <= 0x42) {
        PitChannel *ch = &g_pit[port - 0x40];
        uint16_t v = ch->latched ? ch->latch : ch->reload;
        if (!ch->read_hi) {
            ch->read_hi = true;
            return (uint8_t)(v & 0xFFu);
        } else {
            ch->read_hi = false;
            ch->latched = false;
            return (uint8_t)(v >> 8);
        }
    }
    return 0xFF;
}

void pit_io_out8(uint16_t port, uint8_t val) {
    if (port == 0x43) {
        int ch_idx = (val >> 6) & 3;
        if (ch_idx > 2) return;
        PitChannel *ch = &g_pit[ch_idx];
        uint8_t rw = (val >> 4) & 3;
        if (rw == 0) {
            /* Latch count */
            ch->latch = ch->reload;
            ch->latched = true;
            ch->read_hi = false;
        } else {
            ch->rw_mode = rw;
            ch->mode = (val >> 1) & 7;
            ch->write_hi = false;
            ch->read_hi = false;
        }
        return;
    }
    if (port >= 0x40 && port <= 0x42) {
        PitChannel *ch = &g_pit[port - 0x40];
        if (ch->rw_mode == 1) {
            ch->reload = (ch->reload & 0xFF00u) | val;
        } else if (ch->rw_mode == 2) {
            ch->reload = (ch->reload & 0x00FFu) | ((uint16_t)val << 8);
        } else {
            if (!ch->write_hi) {
                ch->reload = (ch->reload & 0xFF00u) | val;
                ch->write_hi = true;
            } else {
                ch->reload = (ch->reload & 0x00FFu) | ((uint16_t)val << 8);
                ch->write_hi = false;
            }
        }
    }
}

void pit_pump_realtime(DosCpu *cpu) {
    /* Always drain queued keyboard scancodes as INT 09h */
    while (g_sc_head != g_sc_tail && dos_get_flag(cpu, FLAG_IF)) {
        g_last_scancode = g_scancode_q[g_sc_tail];
        g_sc_tail = (g_sc_tail + 1) % KBD_Q_SIZE;
        dos_invoke_irq(cpu, 0x09);
    }

    uint64_t now_us = hal_get_time_us();
    if (g_last_pit_us == 0) {
        g_last_pit_us = now_us;
        return;
    }
    uint64_t elapsed_us = now_us - g_last_pit_us;
    if (elapsed_us == 0) return;
    if (elapsed_us > 100000ull) elapsed_us = 100000ull; /* clamp after pause/cheat menu */
    g_last_pit_us = now_us;

    uint32_t div = g_pit[0].reload ? g_pit[0].reload : 65536u;
    double period_us = (1000000.0 * (double)div) / PIT_CLOCK_HZ;
    if (period_us < 500.0) period_us = 500.0;

    g_pit0_accum += (double)elapsed_us / period_us;
    int n = (int)g_pit0_accum;
    if (n > 0) {
        g_pit0_accum -= (double)n;
        if (n > 4) n = 4; /* prevent spiral of death */
        for (int i = 0; i < n; i++) {
            if (dos_get_flag(cpu, FLAG_IF)) {
                dos_invoke_irq(cpu, 0x08);
            } else if (g_pit_pending_irqs < 4) {
                g_pit_pending_irqs++;
            }
        }
    }
}

void pit_advance_vblank(DosCpu *cpu) {
    if (!hal_is_headless()) {
        pit_pump_realtime(cpu);
        return;
    }

    /* Deterministic headless mode for fast automated tests */
    uint32_t div = g_pit[0].reload ? g_pit[0].reload : 65536u;
    double ticks_per_sec = PIT_CLOCK_HZ / (double)div;
    double ticks_this_vbl = ticks_per_sec / 70.0;
    if (ticks_this_vbl > 32.0) ticks_this_vbl = 32.0;

    g_pit0_accum += ticks_this_vbl;
    int n = (int)g_pit0_accum;
    g_pit0_accum -= (double)n;
    if (n < 1 && ticks_per_sec >= 50.0) n = 1;

    for (int i = 0; i < n; i++) {
        if (dos_get_flag(cpu, FLAG_IF)) {
            dos_invoke_irq(cpu, 0x08);
        } else {
            if (g_pit_pending_irqs < 8) g_pit_pending_irqs++;
        }
    }

    while (g_sc_head != g_sc_tail && dos_get_flag(cpu, FLAG_IF)) {
        g_last_scancode = g_scancode_q[g_sc_tail];
        g_sc_tail = (g_sc_tail + 1) % KBD_Q_SIZE;
        dos_invoke_irq(cpu, 0x09);
    }
}

bool pit_has_pending_irq(void) { return g_pit_pending_irqs > 0; }
void pit_consume_irq(void) { if (g_pit_pending_irqs > 0) g_pit_pending_irqs--; }

bool kbd_has_pending_irq(void) { return g_sc_head != g_sc_tail; }
void kbd_consume_irq(void) {
    if (g_sc_head != g_sc_tail) {
        g_last_scancode = g_scancode_q[g_sc_tail];
        g_sc_tail = (g_sc_tail + 1) % KBD_Q_SIZE;
    }
}

void pit_default_int08(DosCpu *cpu) {
    g_bios_ticks++;
    dos_w16(cpu, 0x0040, 0x006C, (uint16_t)(g_bios_ticks & 0xFFFFu));
    dos_w16(cpu, 0x0040, 0x006E, (uint16_t)(g_bios_ticks >> 16));
}

void kbd_push_scancode(uint8_t scancode) {
    int next = (g_sc_head + 1) % KBD_Q_SIZE;
    if (next != g_sc_tail) {
        g_scancode_q[g_sc_head] = scancode;
        g_sc_head = next;
    }
}

uint8_t kbd_io_in8(uint16_t port) {
    if (port == 0x60) {
        if (getenv("KEEN4_TRACE")) fprintf(stderr, "[trace] KBD in 0x60 -> 0x%02X\n", g_last_scancode);
        return g_last_scancode;
    }
    if (port == 0x61) return g_port61;
    if (port == 0x64) return (g_sc_head != g_sc_tail) ? 0x01 : 0x00;
    return 0x00;
}

void kbd_io_out8(uint16_t port, uint8_t val) {
    if (port == 0x61) g_port61 = val;
}

static uint8_t scancode_to_ascii(uint8_t sc) {
    static const char map[128] = {
        0, 27, '1','2','3','4','5','6','7','8','9','0','-','=', 8, 9,
        'q','w','e','r','t','y','u','i','o','p','[',']', 13, 0,
        'a','s','d','f','g','h','j','k','l',';','\'','`', 0,'\\',
        'z','x','c','v','b','n','m',',','.','/', 0,'*', 0,' ',
    };
    return (sc < 128) ? (uint8_t)map[sc] : 0;
}

void kbd_default_int09(DosCpu *cpu) {
    (void)cpu;
    uint8_t sc = g_last_scancode;
    if ((sc & 0x80u) == 0) {
        uint8_t ascii = scancode_to_ascii(sc);
        uint16_t entry = ((uint16_t)sc << 8) | ascii;
        int next = (g_bk_head + 1) % 32;
        if (next != g_bk_tail) {
            g_bios_key_q[g_bk_head] = entry;
            g_bk_head = next;
        }
    }
}

void kbd_bios_int16(DosCpu *cpu) {
    switch (AH) {
    case 0x00:
    case 0x10: /* Blocking read key */
        if (g_bk_head != g_bk_tail) {
            AX = g_bios_key_q[g_bk_tail];
            g_bk_tail = (g_bk_tail + 1) % 32;
        } else {
            AX = 0x1C0D; /* Enter fallback */
        }
        break;
    case 0x01:
    case 0x11: /* Check keystroke */
        if (g_bk_head != g_bk_tail) {
            AX = g_bios_key_q[g_bk_tail];
            dos_set_flag(cpu, FLAG_ZF, false);
        } else {
            AX = 0;
            dos_set_flag(cpu, FLAG_ZF, true);
        }
        break;
    case 0x02:
    case 0x12: /* Shift flags */
        AL = 0;
        break;
    default:
        break;
    }
}
