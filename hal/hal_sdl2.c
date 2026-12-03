#define _POSIX_C_SOURCE 200809L
#include "hal.h"
#include "cheat_menu.h"
#include "hw_ega.h"
#include "hw_pit_kbd.h"
#include "hw_audio.h"

#include <SDL.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static bool g_headless = false;
static bool g_quit = false;
static SDL_Window *g_win = NULL;
static SDL_Renderer *g_ren = NULL;
static SDL_Texture *g_tex = NULL;
static SDL_AudioDeviceID g_audio_dev = 0;
static uint32_t g_last_frame_ms = 0;
static uint32_t g_cheat_btns = 0;

static void sdl_audio_cb(void *userdata, Uint8 *stream, int len) {
    (void)userdata;
    size_t frames = (size_t)len / (2 * sizeof(int16_t));
    audio_mix_stereo_s16((int16_t *)stream, frames);
}

static uint8_t sdl_scancode_to_xt(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_ESCAPE:    return 0x01;
    case SDL_SCANCODE_1:         return 0x02;
    case SDL_SCANCODE_2:         return 0x03;
    case SDL_SCANCODE_3:         return 0x04;
    case SDL_SCANCODE_4:         return 0x05;
    case SDL_SCANCODE_5:         return 0x06;
    case SDL_SCANCODE_6:         return 0x07;
    case SDL_SCANCODE_7:         return 0x08;
    case SDL_SCANCODE_8:         return 0x09;
    case SDL_SCANCODE_9:         return 0x0A;
    case SDL_SCANCODE_0:         return 0x0B;
    case SDL_SCANCODE_MINUS:     return 0x0C;
    case SDL_SCANCODE_EQUALS:    return 0x0D;
    case SDL_SCANCODE_BACKSPACE: return 0x0E;
    case SDL_SCANCODE_TAB:       return 0x0F;
    case SDL_SCANCODE_Q:         return 0x10;
    case SDL_SCANCODE_W:         return 0x11;
    case SDL_SCANCODE_E:         return 0x12;
    case SDL_SCANCODE_R:         return 0x13;
    case SDL_SCANCODE_T:         return 0x14;
    case SDL_SCANCODE_Y:         return 0x15;
    case SDL_SCANCODE_U:         return 0x16;
    case SDL_SCANCODE_I:         return 0x17;
    case SDL_SCANCODE_O:         return 0x18;
    case SDL_SCANCODE_P:         return 0x19;
    case SDL_SCANCODE_RETURN:    return 0x1C;
    case SDL_SCANCODE_LCTRL:
    case SDL_SCANCODE_RCTRL:     return 0x1D;
    case SDL_SCANCODE_A:         return 0x1E;
    case SDL_SCANCODE_S:         return 0x1F;
    case SDL_SCANCODE_D:         return 0x20;
    case SDL_SCANCODE_F:         return 0x21;
    case SDL_SCANCODE_G:         return 0x22;
    case SDL_SCANCODE_H:         return 0x23;
    case SDL_SCANCODE_J:         return 0x24;
    case SDL_SCANCODE_K:         return 0x25;
    case SDL_SCANCODE_L:         return 0x26;
    case SDL_SCANCODE_LSHIFT:    return 0x2A;
    case SDL_SCANCODE_Z:         return 0x2C;
    case SDL_SCANCODE_X:         return 0x2D;
    case SDL_SCANCODE_C:         return 0x2E;
    case SDL_SCANCODE_V:         return 0x2F;
    case SDL_SCANCODE_B:         return 0x30;
    case SDL_SCANCODE_N:         return 0x31;
    case SDL_SCANCODE_M:         return 0x32;
    case SDL_SCANCODE_RSHIFT:    return 0x36;
    case SDL_SCANCODE_LALT:
    case SDL_SCANCODE_RALT:      return 0x38;
    case SDL_SCANCODE_SPACE:     return 0x39;
    case SDL_SCANCODE_F1:        return 0x3B;
    case SDL_SCANCODE_F2:        return 0x3C;
    case SDL_SCANCODE_F3:        return 0x3D;
    case SDL_SCANCODE_F4:        return 0x3E;
    case SDL_SCANCODE_F5:        return 0x3F;
    case SDL_SCANCODE_F6:        return 0x40;
    case SDL_SCANCODE_F7:        return 0x41;
    case SDL_SCANCODE_F8:        return 0x42;
    case SDL_SCANCODE_F9:        return 0x43;
    case SDL_SCANCODE_F10:       return 0x44;
    case SDL_SCANCODE_UP:        return 0x48;
    case SDL_SCANCODE_LEFT:      return 0x4B;
    case SDL_SCANCODE_RIGHT:     return 0x4D;
    case SDL_SCANCODE_DOWN:      return 0x50;
    default:                     return 0;
    }
}

bool hal_init(bool headless) {
    g_headless = headless;
    g_quit = false;
    if (headless) return true;

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "[hal] SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    g_win = SDL_CreateWindow(
        "Commander Keen 4 - Static Recomp",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        960, 720, SDL_WINDOW_RESIZABLE
    );
    if (!g_win) return false;

    g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!g_ren) g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_SOFTWARE);
    if (!g_ren) return false;

    /* 4:3 CRT aspect ratio logical size */
    SDL_RenderSetLogicalSize(g_ren, 320, 240);
    g_tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, EGA_WIDTH, EGA_HEIGHT);
    if (!g_tex) return false;

    SDL_AudioSpec want, have;
    memset(&want, 0, sizeof(want));
    want.freq = AUDIO_SAMPLE_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = sdl_audio_cb;
    g_audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (g_audio_dev) {
        SDL_PauseAudioDevice(g_audio_dev, 0);
    }

    g_last_frame_ms = SDL_GetTicks();
    return true;
}

void hal_shutdown(void) {
    if (g_headless) return;
    if (g_audio_dev) { SDL_CloseAudioDevice(g_audio_dev); g_audio_dev = 0; }
    if (g_tex) { SDL_DestroyTexture(g_tex); g_tex = NULL; }
    if (g_ren) { SDL_DestroyRenderer(g_ren); g_ren = NULL; }
    if (g_win) { SDL_DestroyWindow(g_win); g_win = NULL; }
    SDL_Quit();
}

void hal_poll_events(void) {
    if (g_headless) return;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) {
            g_quit = true;
        } else if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
            SDL_Scancode s = ev.key.keysym.scancode;
            if (s == SDL_SCANCODE_F9) {
                g_cheat_btns |= CHEAT_BTN_TOGGLE;
            } else if (s == SDL_SCANCODE_F8) {
                g_cheat_btns |= CHEAT_BTN_VKBD;
            } else if (cheat_menu_is_open() || vkbd_is_open()) {
                if (s == SDL_SCANCODE_UP) g_cheat_btns |= CHEAT_BTN_UP;
                else if (s == SDL_SCANCODE_DOWN) g_cheat_btns |= CHEAT_BTN_DOWN;
                else if (s == SDL_SCANCODE_LEFT) g_cheat_btns |= CHEAT_BTN_LEFT;
                else if (s == SDL_SCANCODE_RIGHT) g_cheat_btns |= CHEAT_BTN_RIGHT;
                else if (s == SDL_SCANCODE_RETURN || s == SDL_SCANCODE_SPACE) g_cheat_btns |= CHEAT_BTN_ACCEPT;
                else if (s == SDL_SCANCODE_BACKSPACE) g_cheat_btns |= CHEAT_BTN_VKBD_BS;
                else if (s == SDL_SCANCODE_ESCAPE) g_cheat_btns |= CHEAT_BTN_BACK;
            } else {
                uint8_t sc = sdl_scancode_to_xt(s);
                if (sc) kbd_push_scancode(sc);
            }
        } else if (ev.type == SDL_KEYUP) {
            if (!cheat_menu_is_open() && !vkbd_is_open()) {
                uint8_t sc = sdl_scancode_to_xt(ev.key.keysym.scancode);
                if (sc) kbd_push_scancode((uint8_t)(sc | 0x80u));
            }
        }
    }
}

void hal_present_frame(const uint32_t *rgba_320x200) {
    if (g_headless) return;
    SDL_UpdateTexture(g_tex, NULL, rgba_320x200, EGA_WIDTH * (int)sizeof(uint32_t));
    SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
    SDL_RenderClear(g_ren);
    SDL_Rect dst = {0, 0, 320, 240};
    SDL_RenderCopy(g_ren, g_tex, NULL, &dst);
    SDL_RenderPresent(g_ren);

    /* Pace to ~70 Hz */
    uint32_t now = SDL_GetTicks();
    uint32_t elapsed = now - g_last_frame_ms;
    if (elapsed < 14) SDL_Delay(14 - elapsed);
    g_last_frame_ms = SDL_GetTicks();
}

bool hal_should_quit(void) {
    return g_quit;
}

bool hal_save_ppm(const char *path, const uint32_t *rgba_320x200) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "P6\n%d %d\n255\n", EGA_WIDTH, EGA_HEIGHT);
    for (int i = 0; i < EGA_WIDTH * EGA_HEIGHT; i++) {
        uint32_t px = rgba_320x200[i];
        uint8_t rgb[3] = {
            (uint8_t)((px >> 16) & 0xFFu),
            (uint8_t)((px >> 8) & 0xFFu),
            (uint8_t)(px & 0xFFu),
        };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    return true;
}

uint32_t hal_take_cheat_buttons(void) {
    uint32_t m = g_cheat_btns;
    g_cheat_btns = 0;
    return m;
}

uint64_t hal_get_time_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)(ts.tv_nsec / 1000ull);
}

bool hal_is_headless(void) {
    return g_headless;
}
