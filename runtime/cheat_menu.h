#ifndef CHEAT_MENU_H
#define CHEAT_MENU_H

#include "dos_cpu.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CHEAT_BTN_UP      = 1u << 0,
    CHEAT_BTN_DOWN    = 1u << 1,
    CHEAT_BTN_LEFT    = 1u << 2,
    CHEAT_BTN_RIGHT   = 1u << 3,
    CHEAT_BTN_ACCEPT  = 1u << 4, /* Cross / Enter */
    CHEAT_BTN_BACK    = 1u << 5, /* Circle / Esc */
    CHEAT_BTN_TOGGLE  = 1u << 6, /* L3+R3 / F9 (Cheat Menu) */
    CHEAT_BTN_VKBD    = 1u << 7, /* L3 / F8 (Virtual Keyboard) */
    CHEAT_BTN_VKBD_BS = 1u << 8, /* Square (Backspace) */
    CHEAT_BTN_VKBD_SP = 1u << 9  /* Triangle (Space) */
} CheatBtnMask;

void cheat_menu_init(void);
bool cheat_menu_is_open(void);
void cheat_menu_open(void);
void cheat_menu_close(void);

bool vkbd_is_open(void);

/* Feed edge-triggered button presses; returns true if cheat menu is open (pausing game) */
bool cheat_menu_update(DosCpu *cpu, uint32_t pressed_mask);

/* Composite the cheat menu or virtual keyboard overlay onto the 320x200 RGBA framebuffer */
void cheat_menu_render(DosCpu *cpu, uint32_t *fb_320x200);
void vkbd_render(uint32_t *fb_320x200);

/* Render a clean loading splash while Keen 4 is in DOS text mode 0x03 */
void cheat_menu_draw_loading(uint32_t *fb_320x200);

#ifdef __cplusplus
}
#endif

#endif /* CHEAT_MENU_H */
