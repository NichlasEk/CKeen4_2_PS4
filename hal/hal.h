#ifndef HAL_H
#define HAL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

bool hal_init(bool headless);
void hal_shutdown(void);
void hal_poll_events(void);
void hal_present_frame(const uint32_t *rgba_320x200);
bool hal_should_quit(void);
bool hal_save_ppm(const char *path, const uint32_t *rgba_320x200);
uint32_t hal_take_cheat_buttons(void);
uint64_t hal_get_time_us(void);
bool hal_is_headless(void);

#ifdef __cplusplus
}
#endif

#endif /* HAL_H */
