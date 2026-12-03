#ifndef DOS_RUNTIME_H
#define DOS_RUNTIME_H

#include "dos_cpu.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Standard DOS load layout:
 * 0x0000..0x003F: IVT (256 vectors * 4 bytes)
 * 0x0040..0x004F: BDA (BIOS Data Area)
 * 0x0100:         PSP (256 bytes = 0x10 paragraphs)
 * 0x0110:         MZ executable image load segment
 * ...             MCB conventional memory arena up to 0x9FFF
 * 0xA000..0xAFFF: EGA VRAM (routed to hw_ega.c)
 * 0xF000:0000..:  Virtual BIOS/XMS stubs
 */
#define DOS_PSP_SEG   0x0100u
#define DOS_LOAD_SEG  0x0110u
#define DOS_TOP_SEG   0x9FFFu

/* Virtual XMS entry point segment:offset (F000:0100) */
#define DOS_XMS_SEG   0xF000u
#define DOS_XMS_OFF   0x0100u

/* Lifecycle */
bool dos_runtime_init(DosCpu *cpu, const char *data_dir, const char *exe_path);
void dos_runtime_shutdown(DosCpu *cpu);
void dos_runtime_run(DosCpu *cpu);

/* INT 21h DOS API */
void dos_int21_init(DosCpu *cpu, const char *data_dir, uint16_t heap_start_seg);
void dos_int21_shutdown(void);
void dos_int21(DosCpu *cpu);

/* XMS driver (2 MB extended memory for ID_MM) */
void dos_xms_init(void);
void dos_xms_shutdown(void);
void dos_xms_call(DosCpu *cpu);

/* Hardware IRQ invocation (calls DOS IVT vector if IF=1) */
void dos_invoke_irq(DosCpu *cpu, uint8_t int_num);

#ifdef __cplusplus
}
#endif

#endif /* DOS_RUNTIME_H */
