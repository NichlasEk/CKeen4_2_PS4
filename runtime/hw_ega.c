#include "hw_ega.h"
#include <string.h>

/* 4 bitplanes x 64 KB = 256 KB EGA VRAM */
static uint8_t g_vram[4][65536];
static uint8_t g_latch[4];

static uint8_t g_mode = 0x03;

/* Sequencer (0x3C4/0x3C5) */
static uint8_t g_seq_idx = 0;
static uint8_t g_seq[8];

/* Graphics Controller (0x3CE/0x3CF) */
static uint8_t g_gc_idx = 0;
static uint8_t g_gc[16];

/* CRTC (0x3D4/0x3D5) */
static uint8_t g_crtc_idx = 0;
static uint8_t g_crtc[32];

/* Attribute Controller (0x3C0/0x3C1) */
static bool g_ac_flipflop = false; /* false = index, true = data */
static uint8_t g_ac_idx = 0;
static uint8_t g_ac[32];

/* VBlank state machine for port 0x3DA */
static bool g_in_vbl = false;
static int g_vbl_polls = 0;

/* Standard 16-color EGA palette defaults (6-bit rgBRGB indices) */
static const uint8_t kDefaultEgaPal[16] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07,
    0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F
};

/* Convert 6-bit EGA color (bit5=r', bit4=g', bit3=b', bit2=R, bit1=G, bit0=B) -> 0xFFRRGGBB */
static uint32_t ega6_to_argb(uint8_t c) {
    uint8_t r = (uint8_t)((((c >> 2) & 1u) * 2u + ((c >> 5) & 1u)) * 85u);
    uint8_t g = (uint8_t)((((c >> 1) & 1u) * 2u + ((c >> 4) & 1u)) * 85u);
    uint8_t b = (uint8_t)((((c >> 0) & 1u) * 2u + ((c >> 3) & 1u)) * 85u);
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

void ega_init(void) {
    memset(g_vram, 0, sizeof(g_vram));
    memset(g_latch, 0, sizeof(g_latch));
    memset(g_seq, 0, sizeof(g_seq));
    memset(g_gc, 0, sizeof(g_gc));
    memset(g_crtc, 0, sizeof(g_crtc));
    memset(g_ac, 0, sizeof(g_ac));

    g_seq[2] = 0x0F;  /* Map Mask: all 4 planes enabled */
    g_gc[7] = 0x0F;   /* Color Don't Care */
    g_gc[8] = 0xFF;   /* Bit Mask: all bits enabled */
    g_crtc[0x13] = 20;/* Offset: 20 words = 40 bytes = 320 px */

    for (int i = 0; i < 16; i++) g_ac[i] = kDefaultEgaPal[i];
    g_ac[0x11] = 0x00; /* Overscan */
    g_ac[0x13] = 0x00; /* Pel panning */

    g_mode = 0x03;
    g_ac_flipflop = false;
    g_in_vbl = false;
    g_vbl_polls = 0;
}

void ega_set_mode(uint8_t mode) {
    bool no_clear = (mode & 0x80u) != 0;
    g_mode = mode & 0x7Fu;
    if (!no_clear) {
        memset(g_vram, 0, sizeof(g_vram));
    }
    g_seq[2] = 0x0F;
    g_gc[0] = 0x00;
    g_gc[1] = 0x00;
    g_gc[3] = 0x00;
    g_gc[4] = 0x00;
    g_gc[5] = 0x00;
    g_gc[7] = 0x0F;
    g_gc[8] = 0xFF;
    g_crtc[0x0C] = 0;
    g_crtc[0x0D] = 0;
    g_crtc[0x13] = 20; /* 40 bytes per row */
    for (int i = 0; i < 16; i++) g_ac[i] = kDefaultEgaPal[i];
    g_ac[0x13] = 0;
}

uint8_t ega_get_mode(void) {
    return g_mode;
}

void ega_set_palette_reg(uint8_t idx, uint8_t val) {
    if (idx < 16) g_ac[idx] = val & 0x3Fu;
}

void ega_set_border(uint8_t val) {
    g_ac[0x11] = val & 0x3Fu;
}

static inline uint8_t ror8_val(uint8_t v, uint8_t cnt) {
    cnt &= 7u;
    return cnt ? (uint8_t)((v >> cnt) | (v << (8u - cnt))) : v;
}

static inline uint8_t apply_alu(uint8_t data, uint8_t latch, uint8_t func) {
    switch (func) {
    case 0: return data;
    case 1: return data & latch;
    case 2: return data | latch;
    case 3: return data ^ latch;
    }
    return data;
}

uint8_t ega_mem_read8(uint32_t offset) {
    offset &= 0xFFFFu;
    /* Load all 4 latches from VRAM */
    g_latch[0] = g_vram[0][offset];
    g_latch[1] = g_vram[1][offset];
    g_latch[2] = g_vram[2][offset];
    g_latch[3] = g_vram[3][offset];

    uint8_t read_mode = (g_gc[5] >> 3) & 1u;
    if (read_mode == 0) {
        return g_latch[g_gc[4] & 3u];
    } else {
        /* Read Mode 1: color compare */
        uint8_t col_cmp = g_gc[2] & 0x0Fu;
        uint8_t col_dc = g_gc[7] & 0x0Fu;
        uint8_t res = 0xFFu;
        for (int p = 0; p < 4; p++) {
            if (col_dc & (1u << p)) {
                uint8_t target = (col_cmp & (1u << p)) ? 0xFFu : 0x00u;
                res &= (uint8_t)~(g_latch[p] ^ target);
            }
        }
        return res;
    }
}

void ega_mem_write8(uint32_t offset, uint8_t val) {
    offset &= 0xFFFFu;
    uint8_t map_mask = g_seq[2] & 0x0Fu;
    uint8_t write_mode = g_gc[5] & 3u;
    uint8_t bit_mask = g_gc[8];
    uint8_t rot = g_gc[3] & 7u;
    uint8_t alu_fn = (g_gc[3] >> 3) & 3u;
    uint8_t sr = g_gc[0] & 0x0Fu;
    uint8_t en_sr = g_gc[1] & 0x0Fu;

    if (write_mode == 1) {
        /* Write Mode 1: direct latch copy (Carmack's fast tile blit!) */
        for (int p = 0; p < 4; p++) {
            if (map_mask & (1u << p)) {
                g_vram[p][offset] = g_latch[p];
            }
        }
        return;
    }

    uint8_t rot_val = ror8_val(val, rot);

    for (int p = 0; p < 4; p++) {
        if (!(map_mask & (1u << p))) continue;
        uint8_t src = 0;
        uint8_t mask = bit_mask;

        if (write_mode == 0) {
            if (en_sr & (1u << p)) {
                src = (sr & (1u << p)) ? 0xFFu : 0x00u;
            } else {
                src = rot_val;
            }
            src = apply_alu(src, g_latch[p], alu_fn);
        } else if (write_mode == 2) {
            src = (val & (1u << p)) ? 0xFFu : 0x00u;
            src = apply_alu(src, g_latch[p], alu_fn);
        } else {
            /* Write Mode 3 */
            src = (sr & (1u << p)) ? 0xFFu : 0x00u;
            mask = rot_val & bit_mask;
            src = apply_alu(src, g_latch[p], alu_fn);
        }

        g_vram[p][offset] = (uint8_t)((src & mask) | (g_latch[p] & (uint8_t)~mask));
    }
}

uint8_t ega_io_in8(uint16_t port) {
    switch (port) {
    case 0x03C1:
        return g_ac[g_ac_idx & 0x1Fu];
    case 0x03C4:
        return g_seq_idx;
    case 0x03C5:
        return g_seq[g_seq_idx & 7u];
    case 0x03CE:
        return g_gc_idx;
    case 0x03CF:
        return g_gc[g_gc_idx & 0x0Fu];
    case 0x03D4:
        return g_crtc_idx;
    case 0x03D5:
        return g_crtc[g_crtc_idx & 0x1Fu];
    case 0x03DA:
        /* Input Status Register 1: resets Attribute Controller flip-flop */
        g_ac_flipflop = false;
        if (g_in_vbl) {
            g_in_vbl = false;
            g_vbl_polls = 0;
            return 0x00;
        }
        g_vbl_polls++;
        if (g_vbl_polls >= 2) {
            g_in_vbl = true;
            dos_on_vblank();
            return 0x09; /* VRetrace (bit 3) + Display Disable (bit 0) */
        }
        return 0x00;
    default:
        return 0xFF;
    }
}

void ega_io_out8(uint16_t port, uint8_t val) {
    switch (port) {
    case 0x03C0:
        if (!g_ac_flipflop) {
            g_ac_idx = val & 0x1Fu;
        } else {
            g_ac[g_ac_idx & 0x1Fu] = val;
        }
        g_ac_flipflop = !g_ac_flipflop;
        break;
    case 0x03C4:
        g_seq_idx = val & 7u;
        break;
    case 0x03C5:
        g_seq[g_seq_idx & 7u] = val;
        break;
    case 0x03CE:
        g_gc_idx = val & 0x0Fu;
        break;
    case 0x03CF:
        g_gc[g_gc_idx & 0x0Fu] = val;
        break;
    case 0x03D4:
        g_crtc_idx = val & 0x1Fu;
        break;
    case 0x03D5:
        g_crtc[g_crtc_idx & 0x1Fu] = val;
        break;
    default:
        break;
    }
}

void ega_render_rgba(uint32_t *dst_rgba) {
    uint32_t pal[16];
    for (int i = 0; i < 16; i++) {
        pal[i] = ega6_to_argb(g_ac[i] & 0x3Fu);
    }

    uint16_t start_addr = (uint16_t)(((uint16_t)g_crtc[0x0C] << 8) | g_crtc[0x0D]);
    uint32_t stride = (uint32_t)g_crtc[0x13] * 2u;
    if (stride == 0) stride = 40;
    uint8_t pel_pan = g_ac[0x13] & 7u;

    for (int y = 0; y < EGA_HEIGHT; y++) {
        uint32_t row_base = (uint32_t)start_addr + (uint32_t)y * stride;
        uint32_t *out = dst_rgba + y * EGA_WIDTH;

        /* Preload first byte of each plane for pel panning */
        uint32_t cur_addr = row_base & 0xFFFFu;
        uint8_t p0 = g_vram[0][cur_addr];
        uint8_t p1 = g_vram[1][cur_addr];
        uint8_t p2 = g_vram[2][cur_addr];
        uint8_t p3 = g_vram[3][cur_addr];

        int bit = 7 - pel_pan;
        uint32_t col = 0;
        for (int x = 0; x < EGA_WIDTH; x++) {
            uint8_t idx = (uint8_t)(
                (((p0 >> bit) & 1u) << 0) |
                (((p1 >> bit) & 1u) << 1) |
                (((p2 >> bit) & 1u) << 2) |
                (((p3 >> bit) & 1u) << 3)
            );
            out[x] = pal[idx];
            bit--;
            if (bit < 0) {
                bit = 7;
                col++;
                uint32_t a = (row_base + col) & 0xFFFFu;
                p0 = g_vram[0][a];
                p1 = g_vram[1][a];
                p2 = g_vram[2][a];
                p3 = g_vram[3][a];
            }
        }
    }
}
