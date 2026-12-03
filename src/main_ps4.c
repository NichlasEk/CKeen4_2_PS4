#include "dos_runtime.h"
#include "cheat_menu.h"
#include "hw_ega.h"
#include "hw_pit_kbd.h"
#include "hal.h"

#include <ctype.h>
#include <dirent.h>
#include <orbis/SystemService.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef EUTHERPORT_ENABLED
#include "eutherport_provision.h"
#endif

extern void ps4_trace(const char *msg);

static DosCpu g_cpu;
static uint32_t g_fb[EGA_WIDTH * EGA_HEIGHT];
static int g_text_mode_frames = 0;

void dos_on_render_only(void) {
    hal_poll_events();
    cheat_menu_update(&g_cpu, hal_take_cheat_buttons());
    while (cheat_menu_is_open() && !hal_should_quit()) {
        ega_render_rgba(g_fb);
        cheat_menu_render(&g_cpu, g_fb);
        hal_present_frame(g_fb);
        hal_poll_events();
        cheat_menu_update(&g_cpu, hal_take_cheat_buttons());
    }
    if (ega_get_mode() != 0x0D) {
        cheat_menu_draw_loading(g_fb);
        g_text_mode_frames++;
        /* Auto-dismiss the DOS text startup screen once loaded so there is no blank wait */
        if (g_text_mode_frames == 25) {
            kbd_push_scancode(0x39); /* Space down */
        } else if (g_text_mode_frames == 27) {
            kbd_push_scancode(0x39 | 0x80); /* Space up */
        } else if (g_text_mode_frames > 60 && (g_text_mode_frames % 30) == 0) {
            kbd_push_scancode(0x39);
            kbd_push_scancode(0x39 | 0x80);
        }
    } else {
        ega_render_rgba(g_fb);
        if (vkbd_is_open()) {
            vkbd_render(g_fb);
        }
    }
    hal_present_frame(g_fb);
    if (hal_should_quit()) {
        g_cpu.halted = true;
    }
}

void dos_on_vblank(void) {
    dos_on_render_only();
    pit_advance_vblank(&g_cpu);
}

static bool find_file_ci(const char *dir, const char *name, char *out, size_t out_sz) {
    snprintf(out, out_sz, "%s/%s", dir, name);
    if (access(out, R_OK) == 0) return true;
    DIR *d = opendir(dir);
    if (!d) return false;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcasecmp(ent->d_name, name) == 0) {
            snprintf(out, out_sz, "%s/%s", dir, ent->d_name);
            closedir(d);
            return true;
        }
    }
    closedir(d);
    return false;
}

static bool keen4_data_present(const char *dir) {
    char tmp[512];
    return find_file_ci(dir, "EGAGRAPH.CK4", tmp, sizeof(tmp)) &&
           find_file_ci(dir, "GAMEMAPS.CK4", tmp, sizeof(tmp)) &&
           find_file_ci(dir, "AUDIO.CK4", tmp, sizeof(tmp)) &&
           (find_file_ci(dir, "KEEN4E.EXE", tmp, sizeof(tmp)) ||
            find_file_ci(dir, "KEEN4E_unpacked.exe", tmp, sizeof(tmp)));
}

int main(void) {
    sceSystemServiceHideSplashScreen();
    mkdir("/data/CKeen4", 0777);
#ifdef EUTHERPORT_ENABLED
    const char *data_dir = "/data/CKeen4/EutherPort";
    mkdir(data_dir, 0777);
    ps4_trace("[keen4] EutherPort edition starting");
    if (!keen4_data_present(data_dir)) {
        ps4_trace("[keen4] Game data missing -> starting EutherPort provisioner");
        if (!eutherport_run_provisioner(data_dir)) {
            ps4_trace("[keen4] Provisioner exited without data");
            return 1;
        }
    }
#else
    const char *data_dir = "/data/CKeen4";
    ps4_trace("[keen4] Standard FTP edition starting");
#endif

    char exe_path[512];
    if (!find_file_ci(data_dir, "KEEN4E.EXE", exe_path, sizeof(exe_path)) &&
        !find_file_ci(data_dir, "KEEN4E_unpacked.exe", exe_path, sizeof(exe_path))) {
        ps4_trace("[keen4] ERROR: KEEN4E.EXE not found in data directory");
        return 1;
    }

    if (!hal_init(false)) {
        ps4_trace("[keen4] ERROR: hal_init failed");
        return 1;
    }

    if (!dos_runtime_init(&g_cpu, data_dir, exe_path)) {
        ps4_trace("[keen4] ERROR: dos_runtime_init failed");
        hal_shutdown();
        return 1;
    }

    cheat_menu_init();
    ps4_trace("[keen4] Launching Commander Keen 4!");
    dos_runtime_run(&g_cpu);

    dos_runtime_shutdown(&g_cpu);
    hal_shutdown();
    return 0;
}
