#ifndef HW_PIT_KBD_H
#define HW_PIT_KBD_H

#include "dos_cpu.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void pit_kbd_init(void);

uint8_t pit_io_in8(uint16_t port);
void pit_io_out8(uint16_t port, uint8_t val);

uint8_t kbd_io_in8(uint16_t port);
void kbd_io_out8(uint16_t port, uint8_t val);

/* Called by HAL when a key/button is pressed or released (XT scancode; |0x80 for break) */
void kbd_push_scancode(uint8_t scancode);

/* Called on each 70 Hz VBlank / periodic tick to advance PIT timer */
void pit_advance_vblank(DosCpu *cpu);
void pit_pump_realtime(DosCpu *cpu);

bool pit_has_pending_irq(void);
void pit_consume_irq(void);
bool kbd_has_pending_irq(void);
void kbd_consume_irq(void);

uint32_t pit_get_bios_ticks(void);
uint16_t pit_get_ch2_divisor(void);

void pit_default_int08(DosCpu *cpu);
void kbd_default_int09(DosCpu *cpu);
void kbd_bios_int16(DosCpu *cpu);

#ifdef __cplusplus
}
#endif

#endif /* HW_PIT_KBD_H */
