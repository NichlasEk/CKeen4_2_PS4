#ifndef DOS_CPU_H
#define DOS_CPU_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 8086 FLAGS bits */
#define FLAG_CF 0x0001u
#define FLAG_PF 0x0004u
#define FLAG_AF 0x0010u
#define FLAG_ZF 0x0040u
#define FLAG_SF 0x0080u
#define FLAG_TF 0x0100u
#define FLAG_IF 0x0200u
#define FLAG_DF 0x0400u
#define FLAG_OF 0x0800u

#define DOS_MEM_SIZE 0x110000u /* 1 MB + 64 KB HMA guard */

typedef union {
    uint16_t w;
    struct {
        uint8_t l;
        uint8_t h;
    } b;
} Reg16;

typedef struct DosCpu {
    Reg16 r_ax, r_bx, r_cx, r_dx;
    uint16_t si, di, bp, sp;
    uint16_t cs, ds, es, ss;
    uint16_t ip;
    uint16_t flags;

    uint8_t *mem;
    uint16_t load_seg;
    uint16_t psp_seg;

    bool halted;
    int exit_code;
    uint32_t call_depth;
    uint64_t insn_count;
} DosCpu;

/* Convenience register macros */
#define AX (cpu->r_ax.w)
#define AL (cpu->r_ax.b.l)
#define AH (cpu->r_ax.b.h)
#define BX (cpu->r_bx.w)
#define BL (cpu->r_bx.b.l)
#define BH (cpu->r_bx.b.h)
#define CX (cpu->r_cx.w)
#define CL (cpu->r_cx.b.l)
#define CH (cpu->r_cx.b.h)
#define DX (cpu->r_dx.w)
#define DL (cpu->r_dx.b.l)
#define DH (cpu->r_dx.b.h)
#define SI (cpu->si)
#define DI (cpu->di)
#define BP (cpu->bp)
#define SP (cpu->sp)
#define CS (cpu->cs)
#define DS (cpu->ds)
#define ES (cpu->es)
#define SS (cpu->ss)

/* Hardware EGA memory hooks (implemented in runtime/hw_ega.c) */
uint8_t ega_mem_read8(uint32_t offset);
void ega_mem_write8(uint32_t offset, uint8_t val);

/* Port I/O, interrupts, and dispatch (implemented in runtime/) */
uint8_t dos_io_in8(DosCpu *cpu, uint16_t port);
uint16_t dos_io_in16(DosCpu *cpu, uint16_t port);
void dos_io_out8(DosCpu *cpu, uint16_t port, uint8_t val);
void dos_io_out16(DosCpu *cpu, uint16_t port, uint16_t val);
void dos_int(DosCpu *cpu, uint8_t num);
void dos_dispatch(DosCpu *cpu, uint16_t seg, uint16_t off);
void dos_interp_run(DosCpu *cpu, uint16_t stop_sp);
void dos_check_irq(DosCpu *cpu);
void dos_periodic_irq(DosCpu *cpu);

static inline void dos_tick(DosCpu *cpu) {
    if (__builtin_expect((++cpu->insn_count & 0x7FFu) == 0, 0)) {
        dos_periodic_irq(cpu);
    }
}

/* Linear address helper (wraps at 20-bit A20 boundary) */
static inline uint32_t dos_lin(uint16_t seg, uint16_t off) {
    return (((uint32_t)seg << 4) + (uint32_t)off) & 0xFFFFFu;
}

static inline uint8_t dos_r8(DosCpu *cpu, uint16_t seg, uint16_t off) {
    uint32_t lin = dos_lin(seg, off);
    if (__builtin_expect(lin >= 0xA0000u && lin < 0xB0000u, 0)) {
        return ega_mem_read8(lin - 0xA0000u);
    }
    return cpu->mem[lin];
}

static inline void dos_w8(DosCpu *cpu, uint16_t seg, uint16_t off, uint8_t val) {
    uint32_t lin = dos_lin(seg, off);
    if (__builtin_expect(lin >= 0xA0000u && lin < 0xB0000u, 0)) {
        ega_mem_write8(lin - 0xA0000u, val);
        return;
    }
    cpu->mem[lin] = val;
}

static inline uint16_t dos_r16(DosCpu *cpu, uint16_t seg, uint16_t off) {
    uint32_t lin = dos_lin(seg, off);
    if (__builtin_expect(lin >= 0xA0000u && lin < 0xB0000u, 0)) {
        uint8_t lo = ega_mem_read8(lin - 0xA0000u);
        uint8_t hi = ega_mem_read8(((lin + 1u) & 0xFFFFFu) - 0xA0000u);
        return (uint16_t)lo | ((uint16_t)hi << 8);
    }
    uint8_t lo = cpu->mem[lin];
    uint8_t hi = cpu->mem[(lin + 1u) & 0xFFFFFu];
    return (uint16_t)lo | ((uint16_t)hi << 8);
}

static inline void dos_w16(DosCpu *cpu, uint16_t seg, uint16_t off, uint16_t val) {
    uint32_t lin = dos_lin(seg, off);
    if (__builtin_expect(lin >= 0xA0000u && lin < 0xB0000u, 0)) {
        ega_mem_write8(lin - 0xA0000u, (uint8_t)(val & 0xFFu));
        ega_mem_write8(((lin + 1u) & 0xFFFFFu) - 0xA0000u, (uint8_t)(val >> 8));
        return;
    }
    cpu->mem[lin] = (uint8_t)(val & 0xFFu);
    cpu->mem[(lin + 1u) & 0xFFFFFu] = (uint8_t)(val >> 8);
}

static inline void dos_push16(DosCpu *cpu, uint16_t val) {
    cpu->sp = (uint16_t)(cpu->sp - 2u);
    dos_w16(cpu, cpu->ss, cpu->sp, val);
}

static inline uint16_t dos_pop16(DosCpu *cpu) {
    uint16_t val = dos_r16(cpu, cpu->ss, cpu->sp);
    cpu->sp = (uint16_t)(cpu->sp + 2u);
    return val;
}

/* Parity lookup (even parity of low 8 bits -> FLAG_PF) */
static inline uint16_t dos_pf(uint8_t v) {
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return (v & 1u) ? 0u : FLAG_PF;
}

static inline void dos_set_flag(DosCpu *cpu, uint16_t mask, bool cond) {
    if (cond) cpu->flags |= mask;
    else cpu->flags &= (uint16_t)~mask;
}

static inline bool dos_get_flag(const DosCpu *cpu, uint16_t mask) {
    return (cpu->flags & mask) != 0;
}

static inline void dos_flags_szp8(DosCpu *cpu, uint8_t r) {
    cpu->flags = (uint16_t)((cpu->flags & ~(FLAG_SF | FLAG_ZF | FLAG_PF))
        | ((r & 0x80u) ? FLAG_SF : 0u)
        | (r == 0u ? FLAG_ZF : 0u)
        | dos_pf(r));
}

static inline void dos_flags_szp16(DosCpu *cpu, uint16_t r) {
    cpu->flags = (uint16_t)((cpu->flags & ~(FLAG_SF | FLAG_ZF | FLAG_PF))
        | ((r & 0x8000u) ? FLAG_SF : 0u)
        | (r == 0u ? FLAG_ZF : 0u)
        | dos_pf((uint8_t)r));
}

/* Condition codes */
#define CC_O   (dos_get_flag(cpu, FLAG_OF))
#define CC_NO  (!CC_O)
#define CC_B   (dos_get_flag(cpu, FLAG_CF))
#define CC_AE  (!CC_B)
#define CC_E   (dos_get_flag(cpu, FLAG_ZF))
#define CC_NE  (!CC_E)
#define CC_BE  (dos_get_flag(cpu, FLAG_CF) || dos_get_flag(cpu, FLAG_ZF))
#define CC_A   (!CC_BE)
#define CC_S   (dos_get_flag(cpu, FLAG_SF))
#define CC_NS  (!CC_S)
#define CC_P   (dos_get_flag(cpu, FLAG_PF))
#define CC_NP  (!CC_P)
#define CC_L   (dos_get_flag(cpu, FLAG_SF) != dos_get_flag(cpu, FLAG_OF))
#define CC_GE  (!CC_L)
#define CC_LE  (dos_get_flag(cpu, FLAG_ZF) || CC_L)
#define CC_G   (!CC_LE)

/* ALU operations */
static inline uint8_t dos_add8(DosCpu *cpu, uint8_t a, uint8_t b) {
    uint16_t res = (uint16_t)a + (uint16_t)b;
    uint8_t r = (uint8_t)res;
    dos_flags_szp8(cpu, r);
    dos_set_flag(cpu, FLAG_CF, res > 0xFFu);
    dos_set_flag(cpu, FLAG_OF, ((~(a ^ b)) & (a ^ r) & 0x80u) != 0);
    dos_set_flag(cpu, FLAG_AF, (((a ^ b ^ r) & 0x10u) != 0));
    return r;
}

static inline uint16_t dos_add16(DosCpu *cpu, uint16_t a, uint16_t b) {
    uint32_t res = (uint32_t)a + (uint32_t)b;
    uint16_t r = (uint16_t)res;
    dos_flags_szp16(cpu, r);
    dos_set_flag(cpu, FLAG_CF, res > 0xFFFFu);
    dos_set_flag(cpu, FLAG_OF, ((~(a ^ b)) & (a ^ r) & 0x8000u) != 0);
    dos_set_flag(cpu, FLAG_AF, (((a ^ b ^ r) & 0x10u) != 0));
    return r;
}

static inline uint8_t dos_adc8(DosCpu *cpu, uint8_t a, uint8_t b) {
    uint16_t c = dos_get_flag(cpu, FLAG_CF) ? 1u : 0u;
    uint16_t res = (uint16_t)a + (uint16_t)b + c;
    uint8_t r = (uint8_t)res;
    dos_flags_szp8(cpu, r);
    dos_set_flag(cpu, FLAG_CF, res > 0xFFu);
    dos_set_flag(cpu, FLAG_OF, ((~(a ^ b)) & (a ^ r) & 0x80u) != 0);
    dos_set_flag(cpu, FLAG_AF, (((a ^ b ^ r) & 0x10u) != 0));
    return r;
}

static inline uint16_t dos_adc16(DosCpu *cpu, uint16_t a, uint16_t b) {
    uint32_t c = dos_get_flag(cpu, FLAG_CF) ? 1u : 0u;
    uint32_t res = (uint32_t)a + (uint32_t)b + c;
    uint16_t r = (uint16_t)res;
    dos_flags_szp16(cpu, r);
    dos_set_flag(cpu, FLAG_CF, res > 0xFFFFu);
    dos_set_flag(cpu, FLAG_OF, ((~(a ^ b)) & (a ^ r) & 0x8000u) != 0);
    dos_set_flag(cpu, FLAG_AF, (((a ^ b ^ r) & 0x10u) != 0));
    return r;
}

static inline uint8_t dos_sub8(DosCpu *cpu, uint8_t a, uint8_t b) {
    uint16_t res = (uint16_t)a - (uint16_t)b;
    uint8_t r = (uint8_t)res;
    dos_flags_szp8(cpu, r);
    dos_set_flag(cpu, FLAG_CF, a < b);
    dos_set_flag(cpu, FLAG_OF, ((a ^ b) & (a ^ r) & 0x80u) != 0);
    dos_set_flag(cpu, FLAG_AF, (((a ^ b ^ r) & 0x10u) != 0));
    return r;
}

static inline uint16_t dos_sub16(DosCpu *cpu, uint16_t a, uint16_t b) {
    uint32_t res = (uint32_t)a - (uint32_t)b;
    uint16_t r = (uint16_t)res;
    dos_flags_szp16(cpu, r);
    dos_set_flag(cpu, FLAG_CF, a < b);
    dos_set_flag(cpu, FLAG_OF, ((a ^ b) & (a ^ r) & 0x8000u) != 0);
    dos_set_flag(cpu, FLAG_AF, (((a ^ b ^ r) & 0x10u) != 0));
    return r;
}

static inline uint8_t dos_sbb8(DosCpu *cpu, uint8_t a, uint8_t b) {
    uint16_t c = dos_get_flag(cpu, FLAG_CF) ? 1u : 0u;
    uint16_t res = (uint16_t)a - (uint16_t)b - c;
    uint8_t r = (uint8_t)res;
    dos_flags_szp8(cpu, r);
    dos_set_flag(cpu, FLAG_CF, (uint16_t)a < (uint16_t)b + c);
    dos_set_flag(cpu, FLAG_OF, ((a ^ b) & (a ^ r) & 0x80u) != 0);
    dos_set_flag(cpu, FLAG_AF, (((a ^ b ^ r) & 0x10u) != 0));
    return r;
}

static inline uint16_t dos_sbb16(DosCpu *cpu, uint16_t a, uint16_t b) {
    uint32_t c = dos_get_flag(cpu, FLAG_CF) ? 1u : 0u;
    uint32_t res = (uint32_t)a - (uint32_t)b - c;
    uint16_t r = (uint16_t)res;
    dos_flags_szp16(cpu, r);
    dos_set_flag(cpu, FLAG_CF, (uint32_t)a < (uint32_t)b + c);
    dos_set_flag(cpu, FLAG_OF, ((a ^ b) & (a ^ r) & 0x8000u) != 0);
    dos_set_flag(cpu, FLAG_AF, (((a ^ b ^ r) & 0x10u) != 0));
    return r;
}

static inline uint8_t dos_inc8(DosCpu *cpu, uint8_t a) {
    uint8_t r = (uint8_t)(a + 1u);
    dos_flags_szp8(cpu, r);
    dos_set_flag(cpu, FLAG_OF, a == 0x7Fu);
    dos_set_flag(cpu, FLAG_AF, (r & 0x0Fu) == 0u);
    return r;
}

static inline uint16_t dos_inc16(DosCpu *cpu, uint16_t a) {
    uint16_t r = (uint16_t)(a + 1u);
    dos_flags_szp16(cpu, r);
    dos_set_flag(cpu, FLAG_OF, a == 0x7FFFu);
    dos_set_flag(cpu, FLAG_AF, (r & 0x0Fu) == 0u);
    return r;
}

static inline uint8_t dos_dec8(DosCpu *cpu, uint8_t a) {
    uint8_t r = (uint8_t)(a - 1u);
    dos_flags_szp8(cpu, r);
    dos_set_flag(cpu, FLAG_OF, a == 0x80u);
    dos_set_flag(cpu, FLAG_AF, (a & 0x0Fu) == 0u);
    return r;
}

static inline uint16_t dos_dec16(DosCpu *cpu, uint16_t a) {
    uint16_t r = (uint16_t)(a - 1u);
    dos_flags_szp16(cpu, r);
    dos_set_flag(cpu, FLAG_OF, a == 0x8000u);
    dos_set_flag(cpu, FLAG_AF, (a & 0x0Fu) == 0u);
    return r;
}

static inline uint8_t dos_neg8(DosCpu *cpu, uint8_t a) {
    return dos_sub8(cpu, 0u, a);
}

static inline uint16_t dos_neg16(DosCpu *cpu, uint16_t a) {
    return dos_sub16(cpu, 0u, a);
}

static inline uint8_t dos_and8(DosCpu *cpu, uint8_t a, uint8_t b) {
    uint8_t r = a & b;
    dos_flags_szp8(cpu, r);
    cpu->flags &= (uint16_t)~(FLAG_CF | FLAG_OF);
    return r;
}

static inline uint16_t dos_and16(DosCpu *cpu, uint16_t a, uint16_t b) {
    uint16_t r = a & b;
    dos_flags_szp16(cpu, r);
    cpu->flags &= (uint16_t)~(FLAG_CF | FLAG_OF);
    return r;
}

static inline uint8_t dos_or8(DosCpu *cpu, uint8_t a, uint8_t b) {
    uint8_t r = a | b;
    dos_flags_szp8(cpu, r);
    cpu->flags &= (uint16_t)~(FLAG_CF | FLAG_OF);
    return r;
}

static inline uint16_t dos_or16(DosCpu *cpu, uint16_t a, uint16_t b) {
    uint16_t r = a | b;
    dos_flags_szp16(cpu, r);
    cpu->flags &= (uint16_t)~(FLAG_CF | FLAG_OF);
    return r;
}

static inline uint8_t dos_xor8(DosCpu *cpu, uint8_t a, uint8_t b) {
    uint8_t r = a ^ b;
    dos_flags_szp8(cpu, r);
    cpu->flags &= (uint16_t)~(FLAG_CF | FLAG_OF);
    return r;
}

static inline uint16_t dos_xor16(DosCpu *cpu, uint16_t a, uint16_t b) {
    uint16_t r = a ^ b;
    dos_flags_szp16(cpu, r);
    cpu->flags &= (uint16_t)~(FLAG_CF | FLAG_OF);
    return r;
}

/* Shifts & rotates */
static inline uint8_t dos_shl8(DosCpu *cpu, uint8_t v, uint8_t cnt) {
    cnt &= 0x1Fu;
    if (cnt == 0) return v;
    uint16_t wide = (uint16_t)v << cnt;
    uint8_t r = (uint8_t)wide;
    dos_flags_szp8(cpu, r);
    dos_set_flag(cpu, FLAG_CF, (wide & 0x100u) != 0);
    if (cnt == 1) dos_set_flag(cpu, FLAG_OF, ((r ^ v) & 0x80u) != 0);
    return r;
}

static inline uint16_t dos_shl16(DosCpu *cpu, uint16_t v, uint8_t cnt) {
    cnt &= 0x1Fu;
    if (cnt == 0) return v;
    uint32_t wide = (uint32_t)v << cnt;
    uint16_t r = (uint16_t)wide;
    dos_flags_szp16(cpu, r);
    dos_set_flag(cpu, FLAG_CF, (wide & 0x10000u) != 0);
    if (cnt == 1) dos_set_flag(cpu, FLAG_OF, ((r ^ v) & 0x8000u) != 0);
    return r;
}

static inline uint8_t dos_shr8(DosCpu *cpu, uint8_t v, uint8_t cnt) {
    cnt &= 0x1Fu;
    if (cnt == 0) return v;
    uint8_t cf = (cnt <= 8) ? (uint8_t)((v >> (cnt - 1)) & 1u) : 0u;
    uint8_t r = (cnt < 8) ? (uint8_t)(v >> cnt) : 0u;
    dos_flags_szp8(cpu, r);
    dos_set_flag(cpu, FLAG_CF, cf != 0);
    if (cnt == 1) dos_set_flag(cpu, FLAG_OF, (v & 0x80u) != 0);
    return r;
}

static inline uint16_t dos_shr16(DosCpu *cpu, uint16_t v, uint8_t cnt) {
    cnt &= 0x1Fu;
    if (cnt == 0) return v;
    uint8_t cf = (cnt <= 16) ? (uint8_t)((v >> (cnt - 1)) & 1u) : 0u;
    uint16_t r = (cnt < 16) ? (uint16_t)(v >> cnt) : 0u;
    dos_flags_szp16(cpu, r);
    dos_set_flag(cpu, FLAG_CF, cf != 0);
    if (cnt == 1) dos_set_flag(cpu, FLAG_OF, (v & 0x8000u) != 0);
    return r;
}

static inline uint8_t dos_sar8(DosCpu *cpu, uint8_t v, uint8_t cnt) {
    cnt &= 0x1Fu;
    if (cnt == 0) return v;
    int8_t sv = (int8_t)v;
    uint8_t cf = (cnt < 8) ? (uint8_t)((sv >> (cnt - 1)) & 1) : (uint8_t)((v >> 7) & 1u);
    uint8_t r = (cnt < 8) ? (uint8_t)(sv >> cnt) : (uint8_t)((v & 0x80u) ? 0xFFu : 0x00u);
    dos_flags_szp8(cpu, r);
    dos_set_flag(cpu, FLAG_CF, cf != 0);
    if (cnt == 1) dos_set_flag(cpu, FLAG_OF, false);
    return r;
}

static inline uint16_t dos_sar16(DosCpu *cpu, uint16_t v, uint8_t cnt) {
    cnt &= 0x1Fu;
    if (cnt == 0) return v;
    int16_t sv = (int16_t)v;
    uint8_t cf = (cnt < 16) ? (uint8_t)((sv >> (cnt - 1)) & 1) : (uint8_t)((v >> 15) & 1u);
    uint16_t r = (cnt < 16) ? (uint16_t)(sv >> cnt) : (uint16_t)((v & 0x8000u) ? 0xFFFFu : 0x0000u);
    dos_flags_szp16(cpu, r);
    dos_set_flag(cpu, FLAG_CF, cf != 0);
    if (cnt == 1) dos_set_flag(cpu, FLAG_OF, false);
    return r;
}

static inline uint8_t dos_rol8(DosCpu *cpu, uint8_t v, uint8_t cnt) {
    cnt &= 0x1Fu;
    if (cnt == 0) return v;
    uint8_t c = cnt & 7u;
    uint8_t r = c ? (uint8_t)((v << c) | (v >> (8u - c))) : v;
    dos_set_flag(cpu, FLAG_CF, (r & 1u) != 0);
    if (cnt == 1) dos_set_flag(cpu, FLAG_OF, ((r >> 7) ^ (r & 1u)) != 0);
    return r;
}

static inline uint16_t dos_rol16(DosCpu *cpu, uint16_t v, uint8_t cnt) {
    cnt &= 0x1Fu;
    if (cnt == 0) return v;
    uint8_t c = cnt & 15u;
    uint16_t r = c ? (uint16_t)((v << c) | (v >> (16u - c))) : v;
    dos_set_flag(cpu, FLAG_CF, (r & 1u) != 0);
    if (cnt == 1) dos_set_flag(cpu, FLAG_OF, ((r >> 15) ^ (r & 1u)) != 0);
    return r;
}

static inline uint8_t dos_ror8(DosCpu *cpu, uint8_t v, uint8_t cnt) {
    cnt &= 0x1Fu;
    if (cnt == 0) return v;
    uint8_t c = cnt & 7u;
    uint8_t r = c ? (uint8_t)((v >> c) | (v << (8u - c))) : v;
    dos_set_flag(cpu, FLAG_CF, (r & 0x80u) != 0);
    if (cnt == 1) dos_set_flag(cpu, FLAG_OF, (((r >> 7) ^ (r >> 6)) & 1u) != 0);
    return r;
}

static inline uint16_t dos_ror16(DosCpu *cpu, uint16_t v, uint8_t cnt) {
    cnt &= 0x1Fu;
    if (cnt == 0) return v;
    uint8_t c = cnt & 15u;
    uint16_t r = c ? (uint16_t)((v >> c) | (v << (16u - c))) : v;
    dos_set_flag(cpu, FLAG_CF, (r & 0x8000u) != 0);
    if (cnt == 1) dos_set_flag(cpu, FLAG_OF, (((r >> 15) ^ (r >> 14)) & 1u) != 0);
    return r;
}

static inline uint8_t dos_rcl8(DosCpu *cpu, uint8_t v, uint8_t cnt) {
    cnt = (uint8_t)((cnt & 0x1Fu) % 9u);
    uint8_t cf = dos_get_flag(cpu, FLAG_CF) ? 1u : 0u;
    uint8_t r = v;
    for (uint8_t i = 0; i < cnt; i++) {
        uint8_t ncf = (r >> 7) & 1u;
        r = (uint8_t)((r << 1) | cf);
        cf = ncf;
    }
    dos_set_flag(cpu, FLAG_CF, cf != 0);
    if (cnt == 1) dos_set_flag(cpu, FLAG_OF, (((r >> 7) & 1u) ^ cf) != 0);
    return r;
}

static inline uint16_t dos_rcl16(DosCpu *cpu, uint16_t v, uint8_t cnt) {
    cnt = (uint8_t)((cnt & 0x1Fu) % 17u);
    uint8_t cf = dos_get_flag(cpu, FLAG_CF) ? 1u : 0u;
    uint16_t r = v;
    for (uint8_t i = 0; i < cnt; i++) {
        uint8_t ncf = (uint8_t)((r >> 15) & 1u);
        r = (uint16_t)((r << 1) | cf);
        cf = ncf;
    }
    dos_set_flag(cpu, FLAG_CF, cf != 0);
    if (cnt == 1) dos_set_flag(cpu, FLAG_OF, (((r >> 15) & 1u) ^ cf) != 0);
    return r;
}

static inline uint8_t dos_rcr8(DosCpu *cpu, uint8_t v, uint8_t cnt) {
    cnt = (uint8_t)((cnt & 0x1Fu) % 9u);
    uint8_t cf = dos_get_flag(cpu, FLAG_CF) ? 1u : 0u;
    uint8_t r = v;
    for (uint8_t i = 0; i < cnt; i++) {
        uint8_t ncf = r & 1u;
        r = (uint8_t)((r >> 1) | (cf << 7));
        cf = ncf;
    }
    dos_set_flag(cpu, FLAG_CF, cf != 0);
    if (cnt == 1) dos_set_flag(cpu, FLAG_OF, (((r >> 7) ^ (r >> 6)) & 1u) != 0);
    return r;
}

static inline uint16_t dos_rcr16(DosCpu *cpu, uint16_t v, uint8_t cnt) {
    cnt = (uint8_t)((cnt & 0x1Fu) % 17u);
    uint8_t cf = dos_get_flag(cpu, FLAG_CF) ? 1u : 0u;
    uint16_t r = v;
    for (uint8_t i = 0; i < cnt; i++) {
        uint8_t ncf = (uint8_t)(r & 1u);
        r = (uint16_t)((r >> 1) | ((uint16_t)cf << 15));
        cf = ncf;
    }
    dos_set_flag(cpu, FLAG_CF, cf != 0);
    if (cnt == 1) dos_set_flag(cpu, FLAG_OF, (((r >> 15) ^ (r >> 14)) & 1u) != 0);
    return r;
}

/* Mul / Div */
static inline void dos_mul8(DosCpu *cpu, uint8_t b) {
    uint16_t res = (uint16_t)AL * (uint16_t)b;
    AX = res;
    bool ov = (AH != 0);
    dos_set_flag(cpu, FLAG_CF | FLAG_OF, ov);
}

static inline void dos_mul16(DosCpu *cpu, uint16_t b) {
    uint32_t res = (uint32_t)AX * (uint32_t)b;
    AX = (uint16_t)res;
    DX = (uint16_t)(res >> 16);
    bool ov = (DX != 0);
    dos_set_flag(cpu, FLAG_CF | FLAG_OF, ov);
}

static inline void dos_imul8(DosCpu *cpu, uint8_t b) {
    int16_t res = (int16_t)(int8_t)AL * (int16_t)(int8_t)b;
    AX = (uint16_t)res;
    bool ov = ((int16_t)(int8_t)AL != res);
    dos_set_flag(cpu, FLAG_CF | FLAG_OF, ov);
}

static inline void dos_imul16(DosCpu *cpu, uint16_t b) {
    int32_t res = (int32_t)(int16_t)AX * (int32_t)(int16_t)b;
    AX = (uint16_t)res;
    DX = (uint16_t)((uint32_t)res >> 16);
    bool ov = ((int32_t)(int16_t)AX != res);
    dos_set_flag(cpu, FLAG_CF | FLAG_OF, ov);
}

static inline uint16_t dos_imul16_2(DosCpu *cpu, uint16_t a, uint16_t b) {
    int32_t res = (int32_t)(int16_t)a * (int32_t)(int16_t)b;
    uint16_t r = (uint16_t)res;
    bool ov = ((int32_t)(int16_t)r != res);
    dos_set_flag(cpu, FLAG_CF | FLAG_OF, ov);
    return r;
}

static inline void dos_div8(DosCpu *cpu, uint8_t b) {
    if (b == 0) { dos_int(cpu, 0); return; }
    uint16_t q = AX / b;
    uint16_t rem = AX % b;
    if (q > 0xFFu) { dos_int(cpu, 0); return; }
    AL = (uint8_t)q;
    AH = (uint8_t)rem;
}

static inline void dos_div16(DosCpu *cpu, uint16_t b) {
    if (b == 0) { dos_int(cpu, 0); return; }
    uint32_t num = ((uint32_t)DX << 16) | (uint32_t)AX;
    uint32_t q = num / b;
    uint32_t rem = num % b;
    if (q > 0xFFFFu) { dos_int(cpu, 0); return; }
    AX = (uint16_t)q;
    DX = (uint16_t)rem;
}

static inline void dos_idiv8(DosCpu *cpu, uint8_t b) {
    int8_t sb = (int8_t)b;
    if (sb == 0) { dos_int(cpu, 0); return; }
    int16_t num = (int16_t)AX;
    int16_t q = num / sb;
    int16_t rem = num % sb;
    if (q < -128 || q > 127) { dos_int(cpu, 0); return; }
    AL = (uint8_t)(int8_t)q;
    AH = (uint8_t)(int8_t)rem;
}

static inline void dos_idiv16(DosCpu *cpu, uint16_t b) {
    int16_t sb = (int16_t)b;
    if (sb == 0) { dos_int(cpu, 0); return; }
    int32_t num = (int32_t)(((uint32_t)DX << 16) | (uint32_t)AX);
    int32_t q = num / sb;
    int32_t rem = num % sb;
    if (q < -32768 || q > 32767) { dos_int(cpu, 0); return; }
    AX = (uint16_t)(int16_t)q;
    DX = (uint16_t)(int16_t)rem;
}

/* BCD helpers */
static inline void dos_daa(DosCpu *cpu) {
    uint8_t old_al = AL;
    bool old_cf = dos_get_flag(cpu, FLAG_CF);
    bool cf = false;
    if ((AL & 0x0Fu) > 9u || dos_get_flag(cpu, FLAG_AF)) {
        uint16_t t = (uint16_t)AL + 6u;
        AL = (uint8_t)t;
        cf = old_cf || (t > 0xFFu);
        dos_set_flag(cpu, FLAG_AF, true);
    } else {
        dos_set_flag(cpu, FLAG_AF, false);
    }
    if (old_al > 0x99u || old_cf) {
        AL = (uint8_t)(AL + 0x60u);
        cf = true;
    }
    dos_set_flag(cpu, FLAG_CF, cf);
    dos_flags_szp8(cpu, AL);
}

static inline void dos_das(DosCpu *cpu) {
    uint8_t old_al = AL;
    bool old_cf = dos_get_flag(cpu, FLAG_CF);
    bool cf = false;
    if ((AL & 0x0Fu) > 9u || dos_get_flag(cpu, FLAG_AF)) {
        uint16_t t = (uint16_t)AL - 6u;
        cf = old_cf || (AL < 6u);
        AL = (uint8_t)t;
        dos_set_flag(cpu, FLAG_AF, true);
    } else {
        dos_set_flag(cpu, FLAG_AF, false);
    }
    if (old_al > 0x99u || old_cf) {
        AL = (uint8_t)(AL - 0x60u);
        cf = true;
    }
    dos_set_flag(cpu, FLAG_CF, cf);
    dos_flags_szp8(cpu, AL);
}

static inline void dos_aaa(DosCpu *cpu) {
    if ((AL & 0x0Fu) > 9u || dos_get_flag(cpu, FLAG_AF)) {
        AX = (uint16_t)(AX + 0x0106u);
        dos_set_flag(cpu, FLAG_AF | FLAG_CF, true);
    } else {
        dos_set_flag(cpu, FLAG_AF | FLAG_CF, false);
    }
    AL &= 0x0Fu;
}

static inline void dos_aas(DosCpu *cpu) {
    if ((AL & 0x0Fu) > 9u || dos_get_flag(cpu, FLAG_AF)) {
        AX = (uint16_t)(AX - 0x0106u);
        dos_set_flag(cpu, FLAG_AF | FLAG_CF, true);
    } else {
        dos_set_flag(cpu, FLAG_AF | FLAG_CF, false);
    }
    AL &= 0x0Fu;
}

/* String operations */
static inline int16_t dos_df_step(const DosCpu *cpu, int16_t sz) {
    return dos_get_flag(cpu, FLAG_DF) ? (int16_t)-sz : sz;
}

static inline void dos_movsb(DosCpu *cpu, uint16_t src_seg) {
    int16_t d = dos_df_step(cpu, 1);
    dos_w8(cpu, ES, DI, dos_r8(cpu, src_seg, SI));
    SI = (uint16_t)(SI + d);
    DI = (uint16_t)(DI + d);
}

static inline void dos_movsw(DosCpu *cpu, uint16_t src_seg) {
    int16_t d = dos_df_step(cpu, 2);
    dos_w16(cpu, ES, DI, dos_r16(cpu, src_seg, SI));
    SI = (uint16_t)(SI + d);
    DI = (uint16_t)(DI + d);
}

static inline void dos_rep_movsb(DosCpu *cpu, uint16_t src_seg) {
    int16_t d = dos_df_step(cpu, 1);
    while (CX != 0) {
        dos_w8(cpu, ES, DI, dos_r8(cpu, src_seg, SI));
        SI = (uint16_t)(SI + d);
        DI = (uint16_t)(DI + d);
        CX--;
    }
}

static inline void dos_rep_movsw(DosCpu *cpu, uint16_t src_seg) {
    int16_t d = dos_df_step(cpu, 2);
    while (CX != 0) {
        dos_w16(cpu, ES, DI, dos_r16(cpu, src_seg, SI));
        SI = (uint16_t)(SI + d);
        DI = (uint16_t)(DI + d);
        CX--;
    }
}

static inline void dos_stosb(DosCpu *cpu) {
    int16_t d = dos_df_step(cpu, 1);
    dos_w8(cpu, ES, DI, AL);
    DI = (uint16_t)(DI + d);
}

static inline void dos_stosw(DosCpu *cpu) {
    int16_t d = dos_df_step(cpu, 2);
    dos_w16(cpu, ES, DI, AX);
    DI = (uint16_t)(DI + d);
}

static inline void dos_rep_stosb(DosCpu *cpu) {
    int16_t d = dos_df_step(cpu, 1);
    while (CX != 0) {
        dos_w8(cpu, ES, DI, AL);
        DI = (uint16_t)(DI + d);
        CX--;
    }
}

static inline void dos_rep_stosw(DosCpu *cpu) {
    int16_t d = dos_df_step(cpu, 2);
    while (CX != 0) {
        dos_w16(cpu, ES, DI, AX);
        DI = (uint16_t)(DI + d);
        CX--;
    }
}

static inline void dos_lodsb(DosCpu *cpu, uint16_t src_seg) {
    int16_t d = dos_df_step(cpu, 1);
    AL = dos_r8(cpu, src_seg, SI);
    SI = (uint16_t)(SI + d);
}

static inline void dos_lodsw(DosCpu *cpu, uint16_t src_seg) {
    int16_t d = dos_df_step(cpu, 2);
    AX = dos_r16(cpu, src_seg, SI);
    SI = (uint16_t)(SI + d);
}

static inline void dos_scasb(DosCpu *cpu) {
    int16_t d = dos_df_step(cpu, 1);
    (void)dos_sub8(cpu, AL, dos_r8(cpu, ES, DI));
    DI = (uint16_t)(DI + d);
}

static inline void dos_scasw(DosCpu *cpu) {
    int16_t d = dos_df_step(cpu, 2);
    (void)dos_sub16(cpu, AX, dos_r16(cpu, ES, DI));
    DI = (uint16_t)(DI + d);
}

static inline void dos_repe_scasb(DosCpu *cpu) {
    int16_t d = dos_df_step(cpu, 1);
    while (CX != 0) {
        (void)dos_sub8(cpu, AL, dos_r8(cpu, ES, DI));
        DI = (uint16_t)(DI + d);
        CX--;
        if (!dos_get_flag(cpu, FLAG_ZF)) break;
    }
}

static inline void dos_repne_scasb(DosCpu *cpu) {
    int16_t d = dos_df_step(cpu, 1);
    while (CX != 0) {
        (void)dos_sub8(cpu, AL, dos_r8(cpu, ES, DI));
        DI = (uint16_t)(DI + d);
        CX--;
        if (dos_get_flag(cpu, FLAG_ZF)) break;
    }
}

static inline void dos_cmpsb(DosCpu *cpu, uint16_t src_seg) {
    int16_t d = dos_df_step(cpu, 1);
    (void)dos_sub8(cpu, dos_r8(cpu, src_seg, SI), dos_r8(cpu, ES, DI));
    SI = (uint16_t)(SI + d);
    DI = (uint16_t)(DI + d);
}

static inline void dos_cmpsw(DosCpu *cpu, uint16_t src_seg) {
    int16_t d = dos_df_step(cpu, 2);
    (void)dos_sub16(cpu, dos_r16(cpu, src_seg, SI), dos_r16(cpu, ES, DI));
    SI = (uint16_t)(SI + d);
    DI = (uint16_t)(DI + d);
}

static inline void dos_repe_cmpsb(DosCpu *cpu, uint16_t src_seg) {
    int16_t d = dos_df_step(cpu, 1);
    while (CX != 0) {
        (void)dos_sub8(cpu, dos_r8(cpu, src_seg, SI), dos_r8(cpu, ES, DI));
        SI = (uint16_t)(SI + d);
        DI = (uint16_t)(DI + d);
        CX--;
        if (!dos_get_flag(cpu, FLAG_ZF)) break;
    }
}

static inline void dos_repne_cmpsb(DosCpu *cpu, uint16_t src_seg) {
    int16_t d = dos_df_step(cpu, 1);
    while (CX != 0) {
        (void)dos_sub8(cpu, dos_r8(cpu, src_seg, SI), dos_r8(cpu, ES, DI));
        SI = (uint16_t)(SI + d);
        DI = (uint16_t)(DI + d);
        CX--;
        if (dos_get_flag(cpu, FLAG_ZF)) break;
    }
}

#ifdef __cplusplus
}
#endif

#endif /* DOS_CPU_H */
