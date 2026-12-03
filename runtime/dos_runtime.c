#include "dos_runtime.h"
#include "hw_ega.h"
#include "hw_pit_kbd.h"
#include "hw_audio.h"
#include "relocs.h"
#include "funcs.h"
#include "hal.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---------------------------------------------------------------------------
 * Simple 2 MB XMS driver (INT 2Fh AX=4300h/4310h -> far call F000:0100)
 * Keeps Keen 4's ID_MM completely happy in RAM without disk swapping!
 * --------------------------------------------------------------------------- */
#define XMS_MAX_HANDLES 16
#define XMS_TOTAL_KB    2048u

typedef struct {
    bool used;
    uint32_t size_bytes;
    uint8_t *data;
} XmsBlock;

static XmsBlock g_xms[XMS_MAX_HANDLES];
static uint32_t g_xms_free_kb = XMS_TOTAL_KB;

void dos_xms_init(void) {
    memset(g_xms, 0, sizeof(g_xms));
    g_xms_free_kb = XMS_TOTAL_KB;
}

void dos_xms_shutdown(void) {
    for (int i = 0; i < XMS_MAX_HANDLES; i++) {
        if (g_xms[i].used && g_xms[i].data) {
            free(g_xms[i].data);
            g_xms[i].data = NULL;
            g_xms[i].used = false;
        }
    }
}

void dos_xms_call(DosCpu *cpu) {
    uint8_t fn = AH;
    switch (fn) {
    case 0x00: /* Get XMS version */
        AX = 0x0200; /* XMS 2.00 */
        BX = 0x0200;
        DX = 0x0000; /* No HMA */
        break;
    case 0x08: /* Query free extended memory */
        AX = (uint16_t)g_xms_free_kb;
        DX = (uint16_t)g_xms_free_kb;
        BL = 0;
        break;
    case 0x09: { /* Allocate DX KB */
        uint32_t kb = DX;
        if (kb > g_xms_free_kb) {
            AX = 0; BL = 0xA0;
            break;
        }
        int h = -1;
        for (int i = 1; i < XMS_MAX_HANDLES; i++) {
            if (!g_xms[i].used) { h = i; break; }
        }
        if (h < 0) {
            AX = 0; BL = 0xA1;
            break;
        }
        uint32_t bytes = kb ? kb * 1024u : 1024u;
        g_xms[h].data = (uint8_t *)calloc(1, bytes);
        if (!g_xms[h].data) {
            AX = 0; BL = 0xA0;
            break;
        }
        g_xms[h].used = true;
        g_xms[h].size_bytes = kb * 1024u;
        g_xms_free_kb -= kb;
        AX = 1;
        DX = (uint16_t)h;
        BL = 0;
        break;
    }
    case 0x0A: { /* Free handle DX */
        if (DX >= 1 && DX < XMS_MAX_HANDLES && g_xms[DX].used) {
            g_xms_free_kb += g_xms[DX].size_bytes / 1024u;
            free(g_xms[DX].data);
            g_xms[DX].data = NULL;
            g_xms[DX].used = false;
            AX = 1; BL = 0;
        } else {
            AX = 0; BL = 0xA2;
        }
        break;
    }
    case 0x0B: { /* Move Extended Memory Block (DS:SI -> 16-byte struct) */
        uint32_t len = (uint32_t)dos_r16(cpu, DS, SI) | ((uint32_t)dos_r16(cpu, DS, (uint16_t)(SI + 2)) << 16);
        uint16_t src_h = dos_r16(cpu, DS, (uint16_t)(SI + 4));
        uint16_t src_lo = dos_r16(cpu, DS, (uint16_t)(SI + 6));
        uint16_t src_hi = dos_r16(cpu, DS, (uint16_t)(SI + 8));
        uint16_t dst_h = dos_r16(cpu, DS, (uint16_t)(SI + 10));
        uint16_t dst_lo = dos_r16(cpu, DS, (uint16_t)(SI + 12));
        uint16_t dst_hi = dos_r16(cpu, DS, (uint16_t)(SI + 14));

        uint8_t *src_ptr = NULL;
        uint8_t *dst_ptr = NULL;
        uint32_t src_off = ((uint32_t)src_hi << 16) | src_lo;
        uint32_t dst_off = ((uint32_t)dst_hi << 16) | dst_lo;

        if (src_h == 0) {
            src_ptr = cpu->mem + dos_lin(src_hi, src_lo);
        } else if (src_h < XMS_MAX_HANDLES && g_xms[src_h].used && src_off + len <= g_xms[src_h].size_bytes) {
            src_ptr = g_xms[src_h].data + src_off;
        }
        if (dst_h == 0) {
            dst_ptr = cpu->mem + dos_lin(dst_hi, dst_lo);
        } else if (dst_h < XMS_MAX_HANDLES && g_xms[dst_h].used && dst_off + len <= g_xms[dst_h].size_bytes) {
            dst_ptr = g_xms[dst_h].data + dst_off;
        }

        if (src_ptr && dst_ptr) {
            memmove(dst_ptr, src_ptr, len);
            AX = 1; BL = 0;
        } else {
            AX = 0; BL = 0xA2;
        }
        break;
    }
    default:
        AX = 0;
        BL = 0x80; /* Not implemented */
        break;
    }
}

/* ---------------------------------------------------------------------------
 * Interrupt Dispatcher (INT n)
 * --------------------------------------------------------------------------- */
void dos_int(DosCpu *cpu, uint8_t num) {
    switch (num) {
    case 0x08: /* Default BIOS timer tick */
        pit_default_int08(cpu);
        break;
    case 0x09: /* Default BIOS keyboard ISR */
        kbd_default_int09(cpu);
        break;
    case 0x10: /* Video BIOS (EGA) */
        switch (AH) {
        case 0x00: /* Set video mode */
            if (getenv("KEEN4_TRACE")) fprintf(stderr, "[trace] INT 10h set mode 0x%02X\n", AL);
            ega_set_mode(AL);
            /* Update BDA video mode at 0040:0049 */
            dos_w8(cpu, 0x0040, 0x0049, AL & 0x7Fu);
            break;
        case 0x01: /* Set cursor shape */
        case 0x02: /* Set cursor pos */
        case 0x05: /* Select active display page */
        case 0x06: /* Scroll up */
        case 0x07: /* Scroll down */
            break;
        case 0x03: /* Get cursor pos */
            CX = 0x0607;
            DX = 0x0000;
            break;
        case 0x0E: /* Teletype output */
            putchar((int)AL);
            fflush(stdout);
            break;
        case 0x0F: /* Get video mode */
            AL = ega_get_mode();
            AH = 80;
            BH = 0;
            break;
        case 0x10: /* EGA Palette functions */
            if (AL == 0x00) {
                ega_set_palette_reg(BL, BH);
            } else if (AL == 0x01) {
                ega_set_border(BH);
            } else if (AL == 0x02) {
                for (int i = 0; i < 16; i++) {
                    ega_set_palette_reg((uint8_t)i, dos_r8(cpu, ES, (uint16_t)(DX + i)));
                }
                ega_set_border(dos_r8(cpu, ES, (uint16_t)(DX + 16)));
            }
            break;
        case 0x11: /* Character generator (8x8 font pointer etc.) */
            break;
        case 0x12: /* Alternate function select: BL=10h -> Get EGA info */
            if (BL == 0x10) {
                BH = 0x00; /* Color mode */
                BL = 0x03; /* 256 KB EGA VRAM */
                CH = 0x00;
                CL = 0x09; /* EGA switches */
            }
            break;
        case 0x1A: /* Display Combination Code (report EGA color so Keen 4 uses EGA path) */
            if (AL == 0x00) {
                AL = 0x1A;
                BL = 0x04; /* EGA with color display */
                BH = 0x00;
            }
            break;
        default:
            break;
        }
        break;
    case 0x11: /* Equipment list */
        AX = 0x0021; /* Color video + floppy */
        break;
    case 0x12: /* Conventional memory size in KB */
        AX = 640;
        break;
    case 0x16: /* Keyboard BIOS */
        kbd_bios_int16(cpu);
        break;
    case 0x1A: /* System timer / RTC */
        if (AH == 0x00) {
            uint32_t ticks = pit_get_bios_ticks();
            CX = (uint16_t)(ticks >> 16);
            DX = (uint16_t)(ticks & 0xFFFFu);
            AL = 0;
        }
        break;
    case 0x21: /* MS-DOS API */
        dos_int21(cpu);
        break;
    case 0x2F: /* Multiplex interrupt (XMS detection) */
        if (AX == 0x4300) {
            AL = 0x80; /* XMS driver installed */
        } else if (AX == 0x4310) {
            ES = DOS_XMS_SEG;
            BX = DOS_XMS_OFF;
        }
        break;
    case 0x33: /* Mouse driver stub (not installed) */
        AX = 0x0000;
        BX = 0x0000;
        break;
    case 0x67: /* EMS driver stub (not installed; ID_MM uses XMS) */
        AH = 0x80;
        break;
    default:
        break;
    }
}

/* ---------------------------------------------------------------------------
 * Port I/O Router
 * --------------------------------------------------------------------------- */
uint8_t dos_io_in8(DosCpu *cpu, uint16_t port) {
    (void)cpu;
    if (port >= 0x03B0 && port <= 0x03DF) return ega_io_in8(port);
    if (port >= 0x0040 && port <= 0x0043) return pit_io_in8(port);
    if (port >= 0x0060 && port <= 0x0064) return kbd_io_in8(port);
    if (port == 0x0388 || port == 0x0389) return audio_opl_in8(port);
    if (port == 0x0201) return 0xFF; /* Joystick not connected */
    if (port == 0x0020 || port == 0x0021) return 0x00; /* PIC */
    return 0xFF;
}

uint16_t dos_io_in16(DosCpu *cpu, uint16_t port) {
    uint8_t lo = dos_io_in8(cpu, port);
    uint8_t hi = dos_io_in8(cpu, (uint16_t)(port + 1u));
    return (uint16_t)lo | ((uint16_t)hi << 8);
}

void dos_io_out8(DosCpu *cpu, uint16_t port, uint8_t val) {
    (void)cpu;
    if (port >= 0x03B0 && port <= 0x03DF) { ega_io_out8(port, val); return; }
    if (port >= 0x0040 && port <= 0x0043) { pit_io_out8(port, val); return; }
    if (port == 0x0061) { audio_speaker_out61(val); kbd_io_out8(port, val); return; }
    if (port >= 0x0060 && port <= 0x0064) { kbd_io_out8(port, val); return; }
    if (port == 0x0388 || port == 0x0389) { audio_opl_out8(port, val); return; }
    if (port == 0x0020 || port == 0x0021) { return; } /* PIC EOI / IMR */
}

void dos_io_out16(DosCpu *cpu, uint16_t port, uint16_t val) {
    dos_io_out8(cpu, port, (uint8_t)(val & 0xFFu));
    dos_io_out8(cpu, (uint16_t)(port + 1u), (uint8_t)(val >> 8));
}

/* ---------------------------------------------------------------------------
 * Hardware IRQ Invocation (Timer INT 08h / Keyboard INT 09h)
 * --------------------------------------------------------------------------- */
static bool g_in_irq = false;

void dos_invoke_irq(DosCpu *cpu, uint8_t int_num) {
    if (cpu->halted || g_in_irq || !dos_get_flag(cpu, FLAG_IF)) return;
    uint16_t vec_off = dos_r16(cpu, 0x0000, (uint16_t)(int_num * 4u));
    uint16_t vec_seg = dos_r16(cpu, 0x0000, (uint16_t)(int_num * 4u + 2u));

    if (vec_seg == 0xF000u || (vec_seg == 0 && vec_off == 0)) {
        /* Default BIOS handler */
        dos_int(cpu, int_num);
        return;
    }

    g_in_irq = true;
    uint16_t saved_cs = cpu->cs;
    uint16_t saved_ip = cpu->ip;
    uint16_t saved_flags = cpu->flags;

    dos_push16(cpu, cpu->flags);
    dos_push16(cpu, cpu->cs);
    dos_push16(cpu, cpu->ip);
    dos_set_flag(cpu, FLAG_IF, false);
    cpu->cs = vec_seg;
    cpu->ip = vec_off;
    dos_dispatch(cpu, vec_seg, vec_off);

    cpu->cs = saved_cs;
    cpu->ip = saved_ip;
    cpu->flags = saved_flags;
    g_in_irq = false;
}

void dos_check_irq(DosCpu *cpu) {
    if (cpu->halted || g_in_irq || !dos_get_flag(cpu, FLAG_IF)) return;
    if (kbd_has_pending_irq()) {
        kbd_consume_irq();
        dos_invoke_irq(cpu, 0x09);
    }
    if (pit_has_pending_irq()) {
        pit_consume_irq();
        dos_invoke_irq(cpu, 0x08);
    }
}

static int g_periodic_cnt = 0;
static uint64_t g_last_periodic_render_us = 0;

void dos_periodic_irq(DosCpu *cpu) {
    if (cpu->halted || g_in_irq) return;
    if (!hal_is_headless()) {
        pit_pump_realtime(cpu);
        uint64_t now_us = hal_get_time_us();
        if (g_last_periodic_render_us == 0 || (now_us - g_last_periodic_render_us) >= 16666ull) {
            g_last_periodic_render_us = now_us;
            dos_on_render_only();
        }
        return;
    }

    /* Fast deterministic headless mode */
    if (dos_get_flag(cpu, FLAG_IF)) {
        while (kbd_has_pending_irq() && dos_get_flag(cpu, FLAG_IF)) {
            kbd_consume_irq();
            dos_invoke_irq(cpu, 0x09);
        }
        dos_invoke_irq(cpu, 0x08);
        if (++g_periodic_cnt >= 4) {
            g_periodic_cnt = 0;
            dos_on_render_only();
        }
    }
}

/* ---------------------------------------------------------------------------
 * Clean-room in-memory LZEXE v0.91 unpacker (lets PS4 load original KEEN4E.EXE)
 * --------------------------------------------------------------------------- */
typedef struct {
    const uint8_t *data;
    size_t pos;
    size_t len;
    uint16_t bits;
    int count;
} LzBs;

static uint16_t lz_u16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint16_t lz_read_u16(LzBs *b) {
    if (b->pos + 2 > b->len) return 0;
    uint16_t v = lz_u16(b->data + b->pos);
    b->pos += 2;
    return v;
}

static uint8_t lz_read_u8(LzBs *b) {
    if (b->pos >= b->len) return 0;
    return b->data[b->pos++];
}

static int lz_get_bit(LzBs *b) {
    int bit = b->bits & 1;
    b->bits >>= 1;
    if (--b->count == 0) {
        b->bits = lz_read_u16(b);
        b->count = 16;
    }
    return bit;
}

static bool load_mz_image(const char *exe_path, uint8_t *dst_img, size_t expected_size) {
    int fd = open(exe_path, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "[dos] Failed to open %s\n", exe_path);
        return false;
    }
    off_t fsize = lseek(fd, 0, SEEK_END);
    lseek(fd, 0, SEEK_SET);
    if (fsize < 0x20) {
        close(fd);
        return false;
    }

    uint8_t *raw = (uint8_t *)malloc((size_t)fsize);
    if (!raw) {
        close(fd);
        return false;
    }
    size_t rem = (size_t)fsize;
    uint8_t *p = raw;
    while (rem > 0) {
        ssize_t n = read(fd, p, rem);
        if (n <= 0) break;
        p += n;
        rem -= (size_t)n;
    }
    close(fd);
    if (rem != 0 || raw[0] != 'M' || raw[1] != 'Z') {
        free(raw);
        return false;
    }

    uint16_t hdr_para = lz_u16(raw + 8);
    uint16_t cs = lz_u16(raw + 22);
    uint16_t reloc_off = lz_u16(raw + 24);

    if (reloc_off == 0x1C && fsize >= 0x20 && memcmp(raw + 0x1C, "LZ91", 4) == 0) {
        /* LZEXE v0.91 packed original KEEN4E.EXE -> unpack directly into dst_img */
        size_t info_off = (size_t)(hdr_para + cs) * 16u;
        if (info_off + 14 > (size_t)fsize) { free(raw); return false; }
        uint16_t comp_para = lz_u16(raw + info_off + 8);
        size_t comp_start = (size_t)hdr_para * 16u;
        size_t comp_len = (size_t)comp_para * 16u;
        if (comp_start + comp_len > (size_t)fsize) { free(raw); return false; }

        LzBs bs = { raw + comp_start, 0, comp_len, 0, 16 };
        bs.bits = lz_read_u16(&bs);
        size_t out_pos = 0;

        while (out_pos <= expected_size) {
            if (lz_get_bit(&bs)) {
                if (out_pos < expected_size) dst_img[out_pos] = lz_read_u8(&bs);
                out_pos++;
                continue;
            }
            int length = 0;
            int span = 0;
            if (!lz_get_bit(&bs)) {
                length = ((lz_get_bit(&bs) << 1) | lz_get_bit(&bs)) + 2;
                span = (int)lz_read_u8(&bs) - 256;
            } else {
                uint16_t word = lz_read_u16(&bs);
                uint8_t lo = (uint8_t)(word & 0xFFu);
                uint8_t hi = (uint8_t)(word >> 8);
                span = (int)(((uint16_t)(((hi >> 3) | 0xE0u) << 8)) | lo) - 0x10000;
                uint8_t lb = hi & 0x07u;
                if (lb != 0) {
                    length = (int)lb + 2;
                } else {
                    uint8_t extra = lz_read_u8(&bs);
                    if (extra == 0) break;
                    if (extra == 1) continue;
                    length = (int)extra + 1;
                }
            }
            int src = (int)out_pos + span;
            if (src < 0) { free(raw); return false; }
            for (int i = 0; i < length; i++) {
                if (out_pos < expected_size) dst_img[out_pos] = dst_img[src];
                out_pos++;
                src++;
            }
        }
        free(raw);
        return out_pos == expected_size;
    } else {
        /* Already unpacked MZ executable */
        size_t hdr_size = (size_t)hdr_para * 16u;
        if ((size_t)fsize < hdr_size + expected_size) {
            free(raw);
            return false;
        }
        memcpy(dst_img, raw + hdr_size, expected_size);
        free(raw);
        return true;
    }
}

/* ---------------------------------------------------------------------------
 * Runtime Init / MZ Loader / Execution
 * --------------------------------------------------------------------------- */
bool dos_runtime_init(DosCpu *cpu, const char *data_dir, const char *exe_path) {
    memset(cpu, 0, sizeof(*cpu));
    cpu->mem = (uint8_t *)calloc(1, DOS_MEM_SIZE);
    if (!cpu->mem) return false;

    cpu->psp_seg = DOS_PSP_SEG;
    cpu->load_seg = DOS_LOAD_SEG;
    cpu->flags = FLAG_IF | 0x0002u;

    /* Load MZ binary (either unpacked or original LZEXE v0.91 KEEN4E.EXE) */
    uint8_t *dst = cpu->mem + ((uint32_t)DOS_LOAD_SEG << 4);
    if (!load_mz_image(exe_path, dst, KEEN4_IMAGE_SIZE)) {
        fprintf(stderr, "[dos] Failed to load/unpack MZ image from %s\n", exe_path);
        return false;
    }

    /* Apply MZ relocations */
    for (uint32_t i = 0; i < KEEN4_NUM_RELOCS; i++) {
        uint16_t r_seg = (uint16_t)(DOS_LOAD_SEG + keen4_relocs[i].seg);
        uint16_t r_off = keen4_relocs[i].off;
        uint16_t val = dos_r16(cpu, r_seg, r_off);
        dos_w16(cpu, r_seg, r_off, (uint16_t)(val + DOS_LOAD_SEG));
    }

    /* Set up IVT default BIOS vectors at F000:0000 + IRET stub at F000:0000 */
    cpu->mem[0xF0000u] = 0xCFu; /* IRET */
    for (int i = 0; i < 256; i++) {
        dos_w16(cpu, 0x0000, (uint16_t)(i * 4), 0x0000);
        dos_w16(cpu, 0x0000, (uint16_t)(i * 4 + 2), 0xF000);
    }

    /* Set up BIOS Data Area (BDA at 0040:0000) */
    dos_w16(cpu, 0x0040, 0x0010, 0x0021); /* Equipment word */
    dos_w16(cpu, 0x0040, 0x0013, 640);    /* Conv mem KB */
    dos_w8(cpu, 0x0040, 0x0049, 0x03);    /* Video mode 3 (text) */
    dos_w16(cpu, 0x0040, 0x004A, 80);     /* Columns */
    dos_w16(cpu, 0x0040, 0x0063, 0x03D4); /* CRTC base port */

    /* Set up environment block right before PSP (at 0x00E0:0000) */
    uint16_t env_seg = 0x00E0u;
    const char *env_str = "PATH=C:\\\0COMSPEC=C:\\COMMAND.COM\0";
    memcpy(cpu->mem + ((uint32_t)env_seg << 4), env_str, 31);
    cpu->mem[((uint32_t)env_seg << 4) + 31] = 0;
    cpu->mem[((uint32_t)env_seg << 4) + 32] = 0;

    /* Set up PSP at DOS_PSP_SEG:0000 */
    dos_w16(cpu, DOS_PSP_SEG, 0x0000, 0x20CD);     /* INT 20h */
    dos_w16(cpu, DOS_PSP_SEG, 0x0002, DOS_TOP_SEG);/* Top of memory segment */
    dos_w16(cpu, DOS_PSP_SEG, 0x002C, env_seg);    /* Environment segment */
    dos_w8(cpu, DOS_PSP_SEG, 0x0080, 0);           /* Command line length = 0 */
    dos_w8(cpu, DOS_PSP_SEG, 0x0081, '\r');

    /* Initial CPU registers per DOS MZ loader spec */
    cpu->cs = (uint16_t)(DOS_LOAD_SEG + KEEN4_ORIG_CS);
    cpu->ip = KEEN4_ORIG_IP;
    cpu->ss = (uint16_t)(DOS_LOAD_SEG + KEEN4_ORIG_SS);
    cpu->sp = KEEN4_ORIG_SP;
    cpu->ds = DOS_PSP_SEG;
    cpu->es = DOS_PSP_SEG;

    /* Compute end of program image + stack/BSS for initial heap boundary */
    uint16_t img_end_seg = (uint16_t)(DOS_LOAD_SEG + ((KEEN4_IMAGE_SIZE + 15u) >> 4) + KEEN4_MIN_ALLOC);
    if (img_end_seg < (uint16_t)(cpu->ss + ((cpu->sp + 15u) >> 4) + 0x10u)) {
        img_end_seg = (uint16_t)(cpu->ss + ((cpu->sp + 15u) >> 4) + 0x10u);
    }

    dos_int21_init(cpu, data_dir, img_end_seg);
    dos_xms_init();
    ega_init();
    pit_kbd_init();
    audio_init();

    return true;
}

void dos_runtime_shutdown(DosCpu *cpu) {
    audio_shutdown();
    dos_xms_shutdown();
    dos_int21_shutdown();
    if (cpu->mem) {
        free(cpu->mem);
        cpu->mem = NULL;
    }
}

void dos_runtime_run(DosCpu *cpu) {
    fn_0000_0000(cpu);
}
