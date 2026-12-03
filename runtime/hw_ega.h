#ifndef HW_EGA_H
#define HW_EGA_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EGA_WIDTH  320
#define EGA_HEIGHT 200

void ega_init(void);
void ega_set_mode(uint8_t mode);
uint8_t ega_get_mode(void);

uint8_t ega_mem_read8(uint32_t offset);
void ega_mem_write8(uint32_t offset, uint8_t val);

uint8_t ega_io_in8(uint16_t port);
void ega_io_out8(uint16_t port, uint8_t val);

void ega_set_palette_reg(uint8_t idx, uint8_t val);
void ega_set_border(uint8_t val);

/* Render current EGA planar VRAM to 320x200 0xAABBGGRR / 0xAARRGGBB RGBA buffer */
void ega_render_rgba(uint32_t *dst_rgba);

/* Callbacks invoked on VBlank / periodic render (implemented in main) */
void dos_on_vblank(void);
void dos_on_render_only(void);

#ifdef __cplusplus
}
#endif

#endif /* HW_EGA_H */
