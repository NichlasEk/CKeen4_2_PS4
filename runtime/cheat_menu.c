#include "cheat_menu.h"
#include "hw_ega.h"

#include <stdio.h>
#include <string.h>

/* Verified DGROUP (0x2DBF) offsets from KEEN4E.EXE DebugKeys() */
#define KEEN4_DGROUP_SEG   0x2DBFu
#define OFF_GODMODE        0xC5FFu /* uint16: 0=OFF, 1=ON */
#define OFF_MAPON          0x77E7u /* uint16: 0..18 */
#define OFF_LIVES          0x77E9u /* uint16: lives */
#define OFF_AMMO           0x77D7u /* uint16: Neural Stunner shots */
#define OFF_WETSUIT        0x77DBu /* uint16: 1=owned */
#define OFF_KEYS_BASE      0x77DFu /* uint16[4]: red/yellow/blue/green gems */
#define OFF_PLAYSTATE      0x9D01u /* uint16: 4 = ex_warped */

#define NUM_LEVELS 19
static const char *const kLevelNames[NUM_LEVELS] = {
    "00 SHADOWLANDS MAP",
    "01 BORDER VILLAGE",
    "02 SLUG VILLAGE",
    "03 PERILOUS PIT",
    "04 CAVE OF DESCENDENTS",
    "05 CHASM OF CHILLS",
    "06 CRYSTALUS",
    "07 HILLVILLE",
    "08 SAND YEGO",
    "09 MIRAGIA",
    "10 LIFEWATER OASIS",
    "11 PYRAMID OF MOONS",
    "12 PYRAMID OF SHADOWS",
    "13 PYRAMID OF ANCIENTS",
    "14 PYRAMID OF FORBIDDEN",
    "15 ISLE OF TAR",
    "16 ISLE OF FIRE",
    "17 WELL OF WISHES",
    "18 BWB MEGAROCKET",
};

enum {
    ITEM_GODMODE = 0,
    ITEM_LEVEL_SELECT,
    ITEM_FREE_ITEMS,
    ITEM_EXTRA_LIVES,
    ITEM_RESUME,
    ITEM_COUNT
};

static bool g_open = false;
static int g_cursor = 0;
static int g_selected_level = 1;
static char g_status_msg[48] = "";

/* Compact 5x7 uppercase/digit/symbol bitmap font (5 columns x 7 rows per glyph) */
static const uint8_t *glyph_rows(char c) {
    static const uint8_t kSpace[7] = {0,0,0,0,0,0,0};
    static const uint8_t kDigits[10][7] = {
        {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, /* 0 */
        {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, /* 1 */
        {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, /* 2 */
        {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, /* 3 */
        {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, /* 4 */
        {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, /* 5 */
        {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, /* 6 */
        {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, /* 7 */
        {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, /* 8 */
        {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, /* 9 */
    };
    static const uint8_t kAlpha[26][7] = {
        {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, /* A */
        {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, /* B */
        {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, /* C */
        {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}, /* D */
        {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, /* E */
        {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, /* F */
        {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, /* G */
        {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, /* H */
        {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, /* I */
        {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, /* J */
        {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, /* K */
        {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, /* L */
        {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, /* M */
        {0x11,0x11,0x19,0x15,0x13,0x11,0x11}, /* N */
        {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, /* O */
        {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, /* P */
        {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, /* Q */
        {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, /* R */
        {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, /* S */
        {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, /* T */
        {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, /* U */
        {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, /* V */
        {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}, /* W */
        {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, /* X */
        {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, /* Y */
        {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, /* Z */
    };
    static const uint8_t kColon[7]  = {0x00,0x04,0x04,0x00,0x04,0x04,0x00};
    static const uint8_t kPlus[7]   = {0x00,0x04,0x04,0x1F,0x04,0x04,0x00};
    static const uint8_t kMinus[7]  = {0x00,0x00,0x00,0x1F,0x00,0x00,0x00};
    static const uint8_t kSlash[7]  = {0x01,0x01,0x02,0x04,0x08,0x10,0x10};
    static const uint8_t kLParen[7] = {0x02,0x04,0x08,0x08,0x08,0x04,0x02};
    static const uint8_t kRParen[7] = {0x08,0x04,0x02,0x02,0x02,0x04,0x08};
    static const uint8_t kLt[7]     = {0x02,0x04,0x08,0x10,0x08,0x04,0x02};
    static const uint8_t kGt[7]     = {0x08,0x04,0x02,0x01,0x02,0x04,0x08};
    static const uint8_t kExcl[7]   = {0x04,0x04,0x04,0x04,0x04,0x00,0x04};

    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c >= '0' && c <= '9') return kDigits[c - '0'];
    if (c >= 'A' && c <= 'Z') return kAlpha[c - 'A'];
    if (c == ':') return kColon;
    if (c == '+') return kPlus;
    if (c == '-') return kMinus;
    if (c == '/') return kSlash;
    if (c == '(') return kLParen;
    if (c == ')') return kRParen;
    if (c == '<') return kLt;
    if (c == '>') return kGt;
    if (c == '!') return kExcl;
    return kSpace;
}

static void fill_rect(uint32_t *fb, int x, int y, int w, int h, uint32_t col, bool blend) {
    for (int j = y; j < y + h; j++) {
        if (j < 0 || j >= EGA_HEIGHT) continue;
        for (int i = x; i < x + w; i++) {
            if (i < 0 || i >= EGA_WIDTH) continue;
            uint32_t *dst = &fb[j * EGA_WIDTH + i];
            if (!blend) {
                *dst = col;
            } else {
                uint32_t d = *dst;
                uint32_t r = (((d >> 16) & 0xFFu) + (((col >> 16) & 0xFFu) * 3u)) >> 2;
                uint32_t g = (((d >> 8) & 0xFFu) + (((col >> 8) & 0xFFu) * 3u)) >> 2;
                uint32_t b = ((d & 0xFFu) + ((col & 0xFFu) * 3u)) >> 2;
                *dst = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
        }
    }
}

static void draw_text(uint32_t *fb, int x, int y, const char *s, uint32_t col) {
    for (; *s; s++, x += 6) {
        const uint8_t *rows = glyph_rows(*s);
        for (int r = 0; r < 7; r++) {
            int py = y + r;
            if (py < 0 || py >= EGA_HEIGHT) continue;
            uint8_t bits = rows[r];
            for (int c = 0; c < 5; c++) {
                if (bits & (1u << (4 - c))) {
                    int px = x + c;
                    if (px >= 0 && px < EGA_WIDTH) {
                        fb[py * EGA_WIDTH + px] = col;
                    }
                }
            }
        }
    }
}

static inline uint16_t dgroup_seg(const DosCpu *cpu) {
    return (uint16_t)(cpu->load_seg + KEEN4_DGROUP_SEG);
}

void cheat_menu_init(void) {
    g_open = false;
    g_cursor = 0;
    g_selected_level = 1;
    g_status_msg[0] = '\0';
}

bool cheat_menu_is_open(void) {
    return g_open;
}

void cheat_menu_open(void) {
    g_open = true;
    g_status_msg[0] = '\0';
}

void cheat_menu_close(void) {
    g_open = false;
}

bool cheat_menu_update(DosCpu *cpu, uint32_t pressed_mask) {
    if (pressed_mask & CHEAT_BTN_TOGGLE) {
        g_open = !g_open;
        if (g_open) {
            uint16_t cur_map = dos_r16(cpu, dgroup_seg(cpu), OFF_MAPON);
            if (cur_map < NUM_LEVELS) g_selected_level = (int)cur_map;
            g_status_msg[0] = '\0';
        }
        return g_open;
    }

    if (!g_open) return false;

    if (pressed_mask & CHEAT_BTN_BACK) {
        g_open = false;
        return false;
    }
    if (pressed_mask & CHEAT_BTN_UP) {
        g_cursor = (g_cursor + ITEM_COUNT - 1) % ITEM_COUNT;
    }
    if (pressed_mask & CHEAT_BTN_DOWN) {
        g_cursor = (g_cursor + 1) % ITEM_COUNT;
    }

    if (g_cursor == ITEM_LEVEL_SELECT) {
        if (pressed_mask & CHEAT_BTN_LEFT) {
            g_selected_level = (g_selected_level + NUM_LEVELS - 1) % NUM_LEVELS;
        }
        if (pressed_mask & CHEAT_BTN_RIGHT) {
            g_selected_level = (g_selected_level + 1) % NUM_LEVELS;
        }
    }

    if (pressed_mask & CHEAT_BTN_ACCEPT) {
        uint16_t ds = dgroup_seg(cpu);
        switch (g_cursor) {
        case ITEM_GODMODE: {
            uint16_t cur = dos_r16(cpu, ds, OFF_GODMODE);
            dos_w16(cpu, ds, OFF_GODMODE, cur ? 0u : 1u);
            snprintf(g_status_msg, sizeof(g_status_msg), "GOD MODE %s", cur ? "OFF" : "ON!");
            break;
        }
        case ITEM_LEVEL_SELECT:
            dos_w16(cpu, ds, OFF_MAPON, (uint16_t)g_selected_level);
            dos_w16(cpu, ds, OFF_PLAYSTATE, 4u); /* ex_warped */
            g_open = false;
            return false;
        case ITEM_FREE_ITEMS:
            dos_w16(cpu, ds, OFF_AMMO, 99u);
            dos_w16(cpu, ds, OFF_WETSUIT, 1u);
            for (int i = 0; i < 4; i++) {
                dos_w16(cpu, ds, (uint16_t)(OFF_KEYS_BASE + i * 2u), 99u);
            }
            snprintf(g_status_msg, sizeof(g_status_msg), "99 AMMO + ALL GEMS + WETSUIT!");
            break;
        case ITEM_EXTRA_LIVES: {
            uint16_t lives = dos_r16(cpu, ds, OFF_LIVES);
            lives = (lives + 5u > 99u) ? 99u : (uint16_t)(lives + 5u);
            dos_w16(cpu, ds, OFF_LIVES, lives);
            snprintf(g_status_msg, sizeof(g_status_msg), "LIVES SET TO %u", (unsigned)lives);
            break;
        }
        case ITEM_RESUME:
            g_open = false;
            return false;
        }
    }

    return true;
}

void cheat_menu_render(DosCpu *cpu, uint32_t *fb_320x200) {
    if (!g_open) return;

    uint16_t ds = dgroup_seg(cpu);
    bool god = dos_r16(cpu, ds, OFF_GODMODE) != 0;
    uint16_t lives = dos_r16(cpu, ds, OFF_LIVES);
    uint16_t ammo = dos_r16(cpu, ds, OFF_AMMO);

    /* Centered modal panel (272 x 144) */
    const int bx = 24, by = 28, bw = 272, bh = 144;
    fill_rect(fb_320x200, bx, by, bw, bh, 0xFF0A1636u, true);
    /* Crisp cyan outer border */
    fill_rect(fb_320x200, bx, by, bw, 2, 0xFF55FFFFu, false);
    fill_rect(fb_320x200, bx, by + bh - 2, bw, 2, 0xFF55FFFFu, false);
    fill_rect(fb_320x200, bx, by, 2, bh, 0xFF55FFFFu, false);
    fill_rect(fb_320x200, bx + bw - 2, by, 2, bh, 0xFF55FFFFu, false);

    draw_text(fb_320x200, bx + 48, by + 10, "COMMANDER KEEN 4 CHEATS", 0xFFFFEE55u);
    fill_rect(fb_320x200, bx + 10, by + 21, bw - 20, 1, 0xFF2288AAu, false);

    char line_god[48];
    char line_lvl[48];
    char line_items[48];
    char line_lives[48];
    snprintf(line_god, sizeof(line_god), "GOD MODE (INVINCIBLE): %s", god ? "ON" : "OFF");
    snprintf(line_lvl, sizeof(line_lvl), "WARP: < %s >", kLevelNames[g_selected_level]);
    snprintf(line_items, sizeof(line_items), "FREE ITEMS (AMMO:%u + GEMS)", (unsigned)ammo);
    snprintf(line_lives, sizeof(line_lives), "EXTRA LIVES +5 (NOW:%u)", (unsigned)lives);

    const char *items[ITEM_COUNT] = {
        line_god,
        line_lvl,
        line_items,
        line_lives,
        "RESUME GAME",
    };

    for (int i = 0; i < ITEM_COUNT; i++) {
        int iy = by + 30 + i * 16;
        bool sel = (i == g_cursor);
        if (sel) {
            fill_rect(fb_320x200, bx + 8, iy - 3, bw - 16, 13, 0xFF007A4Au, false);
            draw_text(fb_320x200, bx + 12, iy, ">", 0xFFFFEE55u);
        }
        uint32_t col = sel ? 0xFFFFFFFFu : 0xFFBBDDFFu;
        if (i == ITEM_GODMODE && god) col = sel ? 0xFF88FF88u : 0xFF55FF55u;
        draw_text(fb_320x200, bx + 20, iy, items[i], col);
    }

    if (g_status_msg[0]) {
        draw_text(fb_320x200, bx + 14, by + bh - 26, g_status_msg, 0xFF55FF55u);
    }
    draw_text(fb_320x200, bx + 14, by + bh - 14, "D-PAD:MOVE  X:OK  O/L3+R3:BACK", 0xFF88CCEEu);
}

void cheat_menu_draw_loading(uint32_t *fb_320x200) {
    fill_rect(fb_320x200, 0, 0, EGA_WIDTH, EGA_HEIGHT, 0xFF08142Cu, false);
    fill_rect(fb_320x200, 32, 72, 256, 56, 0xFF0E2248u, false);
    fill_rect(fb_320x200, 32, 72, 256, 2, 0xFF55FFFFu, false);
    fill_rect(fb_320x200, 32, 126, 256, 2, 0xFF55FFFFu, false);
    fill_rect(fb_320x200, 32, 72, 2, 56, 0xFF55FFFFu, false);
    fill_rect(fb_320x200, 286, 72, 2, 56, 0xFF55FFFFu, false);
    draw_text(fb_320x200, 82, 86, "COMMANDER KEEN 4", 0xFFFFEE55u);
    draw_text(fb_320x200, 76, 104, "LOADING GAME DATA...", 0xFF55FFFFu);
}
