#include "hal.h"
#include "cheat_menu.h"
#include "hw_ega.h"
#include "hw_pit_kbd.h"
#include "hw_audio.h"

#include <fcntl.h>
#include <orbis/AudioOut.h>
#include <orbis/Pad.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define VO_WIDTH   1920
#define VO_HEIGHT  1080
#define VO_BUFFERS 3
#define VO_ALIGN   0x200000u

#define AUDIO_CHUNK_FRAMES 256

static int               g_vo_handle = -1;
static OrbisKernelEqueue g_vo_queue = 0;
static off_t             g_vo_dm_off = -1;
static void             *g_vo_base = NULL;
static uint32_t         *g_vo_scanout[VO_BUFFERS];
static size_t            g_vo_mem_size = 0;
static int64_t           g_vo_flips = 0;
static int               g_vo_registered = 0;
static uint64_t          g_last_present_us = 0;
static bool              g_fullscreen_169 = false;
static bool              g_last_aspect = false;

static uint16_t          g_lut_x43[1440];
static uint16_t          g_lut_x169[1920];
static uint16_t          g_lut_y[1080];

static int32_t           g_user_id = -1;
static int32_t           g_pad_handle = -1;
static uint32_t          g_prev_buttons = 0;
static uint8_t           g_prev_dirs = 0;
static uint32_t          g_cheat_btns = 0;
static bool              g_l3r3_held = false;

static int32_t           g_audio_port = -1;
static OrbisPthread      g_audio_thread;
static volatile bool     g_audio_running = false;
static bool              g_quit = false;

void ps4_trace(const char *msg) {
    int fd = open("/data/CKeen4/recomp.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        (void)write(fd, msg, strlen(msg));
        (void)write(fd, "\n", 1);
        close(fd);
    }
}

static void init_scale_luts(void) {
    for (int x = 0; x < 1440; x++) g_lut_x43[x]  = (uint16_t)((x * EGA_WIDTH) / 1440);
    for (int x = 0; x < 1920; x++) g_lut_x169[x] = (uint16_t)((x * EGA_WIDTH) / 1920);
    for (int y = 0; y < 1080; y++) g_lut_y[y]    = (uint16_t)((y * EGA_HEIGHT) / 1080);
}

static void *ps4_audio_thread_fn(void *arg) {
    (void)arg;
    int16_t buf[AUDIO_CHUNK_FRAMES * 2];
    while (g_audio_running) {
        audio_mix_stereo_s16(buf, AUDIO_CHUNK_FRAMES);
        if (g_audio_port >= 0) {
            sceAudioOutOutput(g_audio_port, buf);
        } else {
            sceKernelUsleep(5000);
        }
    }
    return NULL;
}

static void ps4_audio_init(void) {
    int rc = sceAudioOutInit();
    if (rc < 0 && (unsigned)rc != ORBIS_AUDIO_OUT_ERROR_ALREADY_INIT) {
        ps4_trace("[audio] sceAudioOutInit failed");
        return;
    }
    g_audio_port = sceAudioOutOpen(0xFF, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0,
                                   AUDIO_CHUNK_FRAMES, AUDIO_SAMPLE_RATE,
                                   ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
    if (g_audio_port < 0 && g_user_id >= 0) {
        g_audio_port = sceAudioOutOpen(g_user_id, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0,
                                       AUDIO_CHUNK_FRAMES, AUDIO_SAMPLE_RATE,
                                       ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
    }
    if (g_audio_port < 0) {
        ps4_trace("[audio] sceAudioOutOpen failed");
        return;
    }
    int32_t vols[2] = { 32768, 32768 };
    sceAudioOutSetVolume(g_audio_port, 3, vols);
    g_audio_running = true;
    scePthreadCreate(&g_audio_thread, NULL, ps4_audio_thread_fn, NULL, "keen4_audio");
    ps4_trace("[audio] 48 kHz stereo SceAudioOut OK");
}

static void ps4_audio_shutdown(void) {
    if (g_audio_running) {
        g_audio_running = false;
        scePthreadJoin(g_audio_thread, NULL);
    }
    if (g_audio_port >= 0) {
        sceAudioOutClose(g_audio_port);
        g_audio_port = -1;
    }
}

bool hal_init(bool headless) {
    (void)headless;
    g_quit = false;
    ps4_trace("[hal] hal_init start");

    sceSystemServiceHideSplashScreen();

    const size_t img_size = (size_t)VO_WIDTH * VO_HEIGHT * 4u;
    g_vo_mem_size = (img_size * VO_BUFFERS + VO_ALIGN - 1u) & ~((size_t)VO_ALIGN - 1u);

    g_vo_handle = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, NULL);
    if (g_vo_handle < 0) {
        ps4_trace("[vo] sceVideoOutOpen failed");
        return false;
    }
    if (sceKernelCreateEqueue(&g_vo_queue, "keen4-flips") < 0 ||
        sceVideoOutAddFlipEvent(g_vo_queue, g_vo_handle, NULL) < 0 ||
        sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), g_vo_mem_size,
                                      VO_ALIGN, 3 /* WB_ONION */, &g_vo_dm_off) < 0 ||
        sceKernelMapDirectMemory(&g_vo_base, g_vo_mem_size, 0x33, 0, g_vo_dm_off, VO_ALIGN) < 0) {
        ps4_trace("[vo] DirectMemory / Equeue failed");
        return false;
    }
    memset(g_vo_base, 0, g_vo_mem_size);
    void *ptrs[VO_BUFFERS];
    for (int i = 0; i < VO_BUFFERS; i++) {
        g_vo_scanout[i] = (uint32_t *)((uint8_t *)g_vo_base + (size_t)i * img_size);
        ptrs[i] = g_vo_scanout[i];
    }
    OrbisVideoOutBufferAttribute attr;
    sceVideoOutSetBufferAttribute(&attr, 0x80000000u /* B8G8R8A8_SRGB */, 1, 0, VO_WIDTH, VO_HEIGHT, VO_WIDTH);
    if (sceVideoOutRegisterBuffers(g_vo_handle, 0, ptrs, VO_BUFFERS, &attr) < 0) {
        ps4_trace("[vo] sceVideoOutRegisterBuffers failed");
        return false;
    }
    g_vo_registered = 1;
    sceVideoOutSetFlipRate(g_vo_handle, 0);
    init_scale_luts();
    ps4_trace("[vo] 1080p triple-buffered SceVideoOut OK");

    sceUserServiceInitialize(NULL);
    if (sceUserServiceGetInitialUser(&g_user_id) == 0) {
        int prc = scePadInit();
        if (prc == 0 || (uint32_t)prc == 0x80920001u /* ALREADY_INIT */) {
            g_pad_handle = scePadOpen(g_user_id, ORBIS_PAD_PORT_TYPE_STANDARD, 0, NULL);
            if (g_pad_handle < 0) {
                g_pad_handle = scePadGetHandle(g_user_id, ORBIS_PAD_PORT_TYPE_STANDARD, 0);
            }
        }
        ps4_audio_init();
    }

    return true;
}

void hal_shutdown(void) {
    ps4_audio_shutdown();
    if (g_pad_handle >= 0) {
        scePadClose(g_pad_handle);
        g_pad_handle = -1;
    }
    if (g_vo_registered) sceVideoOutUnregisterBuffers(g_vo_handle, 0);
    if (g_vo_handle >= 0) sceVideoOutClose(g_vo_handle);
    if (g_vo_queue) sceKernelDeleteEqueue(g_vo_queue);
    if (g_vo_base) sceKernelMunmap(g_vo_base, g_vo_mem_size);
    if (g_vo_dm_off >= 0) sceKernelReleaseDirectMemory(g_vo_dm_off, g_vo_mem_size);
    g_vo_registered = 0;
    g_vo_handle = -1;
}

static void emit_key_edge(bool now, bool prev, uint8_t scancode) {
    if (now && !prev) kbd_push_scancode(scancode);
    else if (!now && prev) kbd_push_scancode((uint8_t)(scancode | 0x80u));
}

void hal_poll_events(void) {
    if (g_pad_handle < 0) return;
    OrbisPadData pad;
    memset(&pad, 0, sizeof(pad));
    if (scePadReadState(g_pad_handle, &pad) != 0) return;
    if (!pad.connected) return;

    uint32_t b = pad.buttons;
    uint32_t pb = g_prev_buttons;

    /* Combine D-pad and left analog stick (ignore 0,0 uninitialized readings) */
    uint8_t dirs = 0;
    bool stick_valid = (pad.leftStick.x != 0 || pad.leftStick.y != 0);
    if ((b & ORBIS_PAD_BUTTON_UP)    || (stick_valid && pad.leftStick.y < 72))  dirs |= 1u;
    if ((b & ORBIS_PAD_BUTTON_DOWN)  || (stick_valid && pad.leftStick.y > 184)) dirs |= 2u;
    if ((b & ORBIS_PAD_BUTTON_LEFT)  || (stick_valid && pad.leftStick.x < 72))  dirs |= 4u;
    if ((b & ORBIS_PAD_BUTTON_RIGHT) || (stick_valid && pad.leftStick.x > 184)) dirs |= 8u;

    /* L3 + R3 together opens / closes the Cheat Menu */
    bool l3_now = (b & ORBIS_PAD_BUTTON_L3) != 0;
    bool r3_now = (b & ORBIS_PAD_BUTTON_R3) != 0;
    bool l3_prev = (pb & ORBIS_PAD_BUTTON_L3) != 0;
    bool r3_prev = (pb & ORBIS_PAD_BUTTON_R3) != 0;
    bool l3r3_now = l3_now && r3_now;
    if (l3r3_now && !g_l3r3_held) {
        g_cheat_btns |= CHEAT_BTN_TOGGLE;
    } else if (!l3r3_now && !g_l3r3_held) {
        /* L3 alone toggles Virtual On-Screen Keyboard (Save Game / High Scores) */
        if (l3_now && !l3_prev && !r3_now) {
            g_cheat_btns |= CHEAT_BTN_VKBD;
        }
        /* R3 alone toggles 4:3 pillarbox vs 16:9 fullscreen */
        if (r3_now && !r3_prev && !l3_now && !cheat_menu_is_open() && !vkbd_is_open()) {
            g_fullscreen_169 = !g_fullscreen_169;
        }
    }
    if (!l3_now && !r3_now) {
        g_l3r3_held = false;
    } else if (l3r3_now) {
        g_l3r3_held = true;
    }

    if (cheat_menu_is_open() || vkbd_is_open()) {
        if ((dirs & 1u) && !(g_prev_dirs & 1u)) g_cheat_btns |= CHEAT_BTN_UP;
        if ((dirs & 2u) && !(g_prev_dirs & 2u)) g_cheat_btns |= CHEAT_BTN_DOWN;
        if ((dirs & 4u) && !(g_prev_dirs & 4u)) g_cheat_btns |= CHEAT_BTN_LEFT;
        if ((dirs & 8u) && !(g_prev_dirs & 8u)) g_cheat_btns |= CHEAT_BTN_RIGHT;
        if ((b & ORBIS_PAD_BUTTON_CROSS) && !(pb & ORBIS_PAD_BUTTON_CROSS)) g_cheat_btns |= CHEAT_BTN_ACCEPT;
        if ((b & ORBIS_PAD_BUTTON_SQUARE) && !(pb & ORBIS_PAD_BUTTON_SQUARE)) g_cheat_btns |= CHEAT_BTN_VKBD_BS;
        if ((b & ORBIS_PAD_BUTTON_TRIANGLE) && !(pb & ORBIS_PAD_BUTTON_TRIANGLE)) g_cheat_btns |= CHEAT_BTN_VKBD_SP;
        if (((b & ORBIS_PAD_BUTTON_CIRCLE) && !(pb & ORBIS_PAD_BUTTON_CIRCLE)) ||
            ((b & ORBIS_PAD_BUTTON_OPTIONS) && !(pb & ORBIS_PAD_BUTTON_OPTIONS))) {
            g_cheat_btns |= CHEAT_BTN_BACK;
        }
        g_prev_dirs = dirs;
        g_prev_buttons = b;
        return;
    }

    emit_key_edge((dirs & 1u) != 0, (g_prev_dirs & 1u) != 0, 0x48); /* Up */
    emit_key_edge((dirs & 2u) != 0, (g_prev_dirs & 2u) != 0, 0x50); /* Down */
    emit_key_edge((dirs & 4u) != 0, (g_prev_dirs & 4u) != 0, 0x4B); /* Left */
    emit_key_edge((dirs & 8u) != 0, (g_prev_dirs & 8u) != 0, 0x4D); /* Right */
    g_prev_dirs = dirs;

    /* DualShock 4 -> DOS XT scancodes */
    emit_key_edge((b & ORBIS_PAD_BUTTON_CROSS) != 0,    (pb & ORBIS_PAD_BUTTON_CROSS) != 0,    0x1D); /* Ctrl (Jump) */
    emit_key_edge((b & ORBIS_PAD_BUTTON_CIRCLE) != 0,   (pb & ORBIS_PAD_BUTTON_CIRCLE) != 0,   0x38); /* Alt (Pogo) */
    emit_key_edge((b & ORBIS_PAD_BUTTON_SQUARE) != 0,   (pb & ORBIS_PAD_BUTTON_SQUARE) != 0,   0x39); /* Space (Shoot) */
    emit_key_edge((b & ORBIS_PAD_BUTTON_TRIANGLE) != 0, (pb & ORBIS_PAD_BUTTON_TRIANGLE) != 0, 0x1C); /* Enter (Status/Confirm) */
    emit_key_edge((b & ORBIS_PAD_BUTTON_OPTIONS) != 0,  (pb & ORBIS_PAD_BUTTON_OPTIONS) != 0,  0x01); /* Esc (Menu) */
    emit_key_edge((b & ORBIS_PAD_BUTTON_L1) != 0,       (pb & ORBIS_PAD_BUTTON_L1) != 0,       0x3C); /* F2 (Save) */
    emit_key_edge((b & ORBIS_PAD_BUTTON_R1) != 0,       (pb & ORBIS_PAD_BUTTON_R1) != 0,       0x3D); /* F3 (Load) */
    emit_key_edge((b & ORBIS_PAD_BUTTON_L2) != 0,       (pb & ORBIS_PAD_BUTTON_L2) != 0,       0x15); /* Y */
    emit_key_edge((b & ORBIS_PAD_BUTTON_R2) != 0,       (pb & ORBIS_PAD_BUTTON_R2) != 0,       0x31); /* N */

    g_prev_buttons = b;
}

void hal_present_frame(const uint32_t *rgba_320x200) {
    if (!g_vo_registered) return;

    /* Pace to ~60 Hz so periodic renders don't flood the VSync flip queue */
    uint64_t now_us = sceKernelGetProcessTime();
    if (g_last_present_us != 0 && (now_us - g_last_present_us) < 15000u) {
        return;
    }

    /* Wait for previous flip to complete when triple-buffer queue is full */
    if (g_vo_flips >= 2) {
        OrbisKernelEvent ev;
        int out_num = 0;
        OrbisKernelUseconds timeout = 33333;
        sceKernelWaitEqueue(g_vo_queue, &ev, 1, &out_num, &timeout);
    }

    int idx = (int)(g_vo_flips % VO_BUFFERS);
    uint32_t *dst_base = g_vo_scanout[idx];

    if (g_fullscreen_169 != g_last_aspect) {
        for (int i = 0; i < VO_BUFFERS; i++) {
            memset(g_vo_scanout[i], 0, (size_t)VO_WIDTH * VO_HEIGHT * 4u);
        }
        g_last_aspect = g_fullscreen_169;
    }

    if (g_fullscreen_169) {
        for (int y = 0; y < VO_HEIGHT; y++) {
            const uint32_t *src_row = rgba_320x200 + (size_t)g_lut_y[y] * EGA_WIDTH;
            uint32_t *dst_row = dst_base + (size_t)y * VO_WIDTH;
            for (int x = 0; x < VO_WIDTH; x++) {
                dst_row[x] = src_row[g_lut_x169[x]];
            }
        }
    } else {
        /* 4:3 pillarbox: 1440x1080 centered at x=240 */
        for (int y = 0; y < VO_HEIGHT; y++) {
            const uint32_t *src_row = rgba_320x200 + (size_t)g_lut_y[y] * EGA_WIDTH;
            uint32_t *dst_row = dst_base + (size_t)y * VO_WIDTH + 240;
            for (int x = 0; x < 1440; x++) {
                dst_row[x] = src_row[g_lut_x43[x]];
            }
        }
    }

    sceVideoOutSubmitFlip(g_vo_handle, idx, ORBIS_VIDEO_OUT_FLIP_VSYNC, g_vo_flips + 1);
    g_vo_flips++;
    g_last_present_us = sceKernelGetProcessTime();
}

bool hal_should_quit(void) {
    return g_quit;
}

bool hal_save_ppm(const char *path, const uint32_t *rgba_320x200) {
    (void)path;
    (void)rgba_320x200;
    return false;
}

uint32_t hal_take_cheat_buttons(void) {
    uint32_t m = g_cheat_btns;
    g_cheat_btns = 0;
    return m;
}

uint64_t hal_get_time_us(void) {
    return (uint64_t)sceKernelGetProcessTime();
}

bool hal_is_headless(void) {
    return false;
}
