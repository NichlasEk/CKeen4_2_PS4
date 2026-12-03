#include "dos_runtime.h"
#include "cheat_menu.h"
#include "hw_ega.h"
#include "hw_pit_kbd.h"
#include "hal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static DosCpu g_cpu;
static uint32_t g_fb[EGA_WIDTH * EGA_HEIGHT];
static int g_max_frames = 0;
static int g_frame_count = 0;
static const char *g_screenshot_path = NULL;
static bool g_inject_keys = false;
static bool g_headless_mode = false;
static bool g_test_cheat = false;
static bool g_test_load = false;

void dos_on_render_only(void) {
    hal_poll_events();

    /* Optional automated key injection for headless testing */
    if (g_inject_keys) {
        if (g_frame_count == 200) kbd_push_scancode(0x01);       /* Esc -> skip text screen */
        if (g_frame_count == 206) kbd_push_scancode(0x01 | 0x80);
        if (g_frame_count == 420) kbd_push_scancode(0x01);       /* Esc -> open Main Menu from title */
        if (g_frame_count == 426) kbd_push_scancode(0x01 | 0x80);
        if (g_test_load) {
            if (g_frame_count == 650) kbd_push_scancode(0x1C);   /* Enter -> New Game Menu */
            if (g_frame_count == 656) kbd_push_scancode(0x1C | 0x80);
            if (g_frame_count == 720) kbd_push_scancode(0x1C);   /* Enter -> Begin Normal Game */
            if (g_frame_count == 726) kbd_push_scancode(0x1C | 0x80);
            if (g_frame_count == 980) kbd_push_scancode(0x1C);   /* Enter -> Begin Normal Game */
            if (g_frame_count == 986) kbd_push_scancode(0x1C | 0x80);
            if (g_frame_count == 1250) kbd_push_scancode(0x01);  /* Esc -> Main Menu (starts on RETURN TO GAME) */
            if (g_frame_count == 1256) kbd_push_scancode(0x01 | 0x80);
            if (g_frame_count == 1360) kbd_push_scancode(0x48);  /* Up -> CONFIGURE */
            if (g_frame_count == 1364) kbd_push_scancode(0x48 | 0x80);
            if (g_frame_count == 1380) kbd_push_scancode(0x48);  /* Up -> SAVE GAME */
            if (g_frame_count == 1384) kbd_push_scancode(0x48 | 0x80);
            if (g_frame_count == 1400) kbd_push_scancode(0x48);  /* Up -> LOAD GAME */
            if (g_frame_count == 1404) kbd_push_scancode(0x48 | 0x80);
            if (g_frame_count == 1430) kbd_push_scancode(0x1C);  /* Enter -> Open Load Menu */
            if (g_frame_count == 1436) kbd_push_scancode(0x1C | 0x80);
            if (g_frame_count == 1510) kbd_push_scancode(0x1C);  /* Enter -> Load SAVEGAM0.CK4! */
            if (g_frame_count == 1516) kbd_push_scancode(0x1C | 0x80);
            if (g_frame_count == 1580) kbd_push_scancode(0x15);  /* Y -> confirm */
            if (g_frame_count == 1586) kbd_push_scancode(0x15 | 0x80);
            if (g_frame_count == 1920) kbd_push_scancode(0x39);  /* Space -> unpause after load! */
            if (g_frame_count == 1926) kbd_push_scancode(0x39 | 0x80);
            if (g_frame_count == 1960) kbd_push_scancode(0x48);  /* Up -> walk on map! */
            if (g_frame_count == 2020) kbd_push_scancode(0x48 | 0x80);
        } else {
            if (g_frame_count == 650) kbd_push_scancode(0x1C);   /* Enter -> New Game Menu */
            if (g_frame_count == 656) kbd_push_scancode(0x1C | 0x80);
            if (g_frame_count == 720) kbd_push_scancode(0x1C);   /* Enter -> Begin Normal Game */
            if (g_frame_count == 726) kbd_push_scancode(0x1C | 0x80);
            if (g_frame_count == 980) kbd_push_scancode(0x1C);   /* Enter -> Begin Normal Game */
            if (g_frame_count == 986) kbd_push_scancode(0x1C | 0x80);
        }
    }

    uint32_t cbtns = hal_take_cheat_buttons();
    if (g_test_cheat) {
        if (g_frame_count == 1280) cbtns |= CHEAT_BTN_TOGGLE;    /* Open cheat menu */
        if (g_frame_count == 1285) cbtns |= CHEAT_BTN_ACCEPT;    /* Toggle God Mode ON */
        if (g_frame_count == 1290) cbtns |= CHEAT_BTN_DOWN;      /* Move to Level Select */
        if (g_frame_count == 1295) cbtns |= CHEAT_BTN_RIGHT;     /* Select 01 Border Village */
        if (g_frame_count == 1310) cbtns |= CHEAT_BTN_ACCEPT;    /* Warp to Border Village! */
    }
    cheat_menu_update(&g_cpu, cbtns);

    if (!g_headless_mode) {
        while (cheat_menu_is_open() && !hal_should_quit()) {
            ega_render_rgba(g_fb);
            cheat_menu_render(&g_cpu, g_fb);
            hal_present_frame(g_fb);
            hal_poll_events();
            cheat_menu_update(&g_cpu, hal_take_cheat_buttons());
        }
    }

    if (ega_get_mode() != 0x0D && !g_headless_mode) {
        cheat_menu_draw_loading(g_fb);
        static int s_txt_frames = 0;
        s_txt_frames++;
        if (s_txt_frames == 25) kbd_push_scancode(0x39);
        else if (s_txt_frames == 27) kbd_push_scancode(0x39 | 0x80);
        else if (s_txt_frames > 60 && (s_txt_frames % 30) == 0) {
            kbd_push_scancode(0x39);
            kbd_push_scancode(0x39 | 0x80);
        }
    } else {
        ega_render_rgba(g_fb);
    }
    if (cheat_menu_is_open()) {
        cheat_menu_render(&g_cpu, g_fb);
    } else if (vkbd_is_open()) {
        vkbd_render(g_fb);
    }
    hal_present_frame(g_fb);
    g_frame_count++;

    if (hal_should_quit() || (g_max_frames > 0 && g_frame_count >= g_max_frames)) {
        if (g_screenshot_path) {
            if (hal_save_ppm(g_screenshot_path, g_fb)) {
                extern uint32_t audio_get_opl_writes(void);
                extern uint32_t audio_get_opl_keyons(void);
                printf("[keen4] Saved screenshot (%dx%d, frame %d) to %s (opl_writes=%u keyons=%u)\n",
                       EGA_WIDTH, EGA_HEIGHT, g_frame_count, g_screenshot_path,
                       audio_get_opl_writes(), audio_get_opl_keyons());
            }
        }
        g_cpu.halted = true;
        dos_runtime_shutdown(&g_cpu);
        hal_shutdown();
        exit(0);
    }
}

void dos_on_vblank(void) {
    dos_on_render_only();
    pit_advance_vblank(&g_cpu);
}

int main(int argc, char **argv) {
    bool headless = false;
    const char *data_dir = "data/CKeen4";
    const char *exe_path = "extracted/KEEN4E_unpacked.exe";

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--headless") == 0) {
            headless = true;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            g_max_frames = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
            g_screenshot_path = argv[++i];
        } else if (strcmp(argv[i], "--data-dir") == 0 && i + 1 < argc) {
            data_dir = argv[++i];
        } else if (strcmp(argv[i], "--exe") == 0 && i + 1 < argc) {
            exe_path = argv[++i];
        } else if (strcmp(argv[i], "--auto-keys") == 0) {
            g_inject_keys = true;
        } else if (strcmp(argv[i], "--test-cheat") == 0) {
            g_inject_keys = true;
            g_test_cheat = true;
        } else if (strcmp(argv[i], "--test-load") == 0) {
            g_inject_keys = true;
            g_test_load = true;
        }
    }
    g_headless_mode = headless;
    cheat_menu_init();

    if (!hal_init(headless)) {
        fprintf(stderr, "[keen4] HAL init failed\n");
        return 1;
    }

    if (!dos_runtime_init(&g_cpu, data_dir, exe_path)) {
        fprintf(stderr, "[keen4] DOS runtime init failed\n");
        hal_shutdown();
        return 1;
    }

    printf("[keen4] Starting Commander Keen 4 (data=%s, headless=%d, max_frames=%d)\n",
           data_dir, headless ? 1 : 0, g_max_frames);
    dos_runtime_run(&g_cpu);
    printf("[keen4] Exited after %d frames (exit_code=%d)\n", g_frame_count, g_cpu.exit_code);

    dos_runtime_shutdown(&g_cpu);
    hal_shutdown();
    return 0;
}
