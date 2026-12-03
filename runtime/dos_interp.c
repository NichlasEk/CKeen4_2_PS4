#include "dos_runtime.h"
#include <stdio.h>

/*
 * Lightweight 16-bit real-mode x86 fallback interpreter.
 * Primarily handles:
 *  1. Virtual XMS far call at F000:0100
 *  2. Keen 4's dynamically generated "compiled scalers" (VW_CompileScaler in heap RAM)
 *  3. Any indirect jump/call targets not statically lifted
 */

static uint8_t fetch8(DosCpu *cpu) {
    uint8_t v = dos_r8(cpu, cpu->cs, cpu->ip);
    cpu->ip = (uint16_t)(cpu->ip + 1u);
    return v;
}

static uint16_t fetch16(DosCpu *cpu) {
    uint8_t lo = fetch8(cpu);
    uint8_t hi = fetch8(cpu);
    return (uint16_t)lo | ((uint16_t)hi << 8);
}

static uint8_t *reg8_ptr(DosCpu *cpu, int idx) {
    switch (idx & 7) {
    case 0: return &cpu->r_ax.b.l;
    case 1: return &cpu->r_cx.b.l;
    case 2: return &cpu->r_dx.b.l;
    case 3: return &cpu->r_bx.b.l;
    case 4: return &cpu->r_ax.b.h;
    case 5: return &cpu->r_cx.b.h;
    case 6: return &cpu->r_dx.b.h;
    case 7: return &cpu->r_bx.b.h;
    }
    return &cpu->r_ax.b.l;
}

static uint16_t *reg16_ptr(DosCpu *cpu, int idx) {
    switch (idx & 7) {
    case 0: return &cpu->r_ax.w;
    case 1: return &cpu->r_cx.w;
    case 2: return &cpu->r_dx.w;
    case 3: return &cpu->r_bx.w;
    case 4: return &cpu->sp;
    case 5: return &cpu->bp;
    case 6: return &cpu->si;
    case 7: return &cpu->di;
    }
    return &cpu->r_ax.w;
}

static uint16_t *sreg_ptr(DosCpu *cpu, int idx) {
    switch (idx & 3) {
    case 0: return &cpu->es;
    case 1: return &cpu->cs;
    case 2: return &cpu->ss;
    case 3: return &cpu->ds;
    }
    return &cpu->ds;
}

typedef struct {
    bool is_reg;
    int reg;
    uint16_t seg;
    uint16_t ea;
} ModRm;

static ModRm decode_modrm(DosCpu *cpu, uint8_t modrm, int seg_ovr) {
    ModRm m = {0};
    int mod = (modrm >> 6) & 3;
    int rm = modrm & 7;
    if (mod == 3) {
        m.is_reg = true;
        m.reg = rm;
        return m;
    }
    uint16_t ea = 0;
    bool use_ss = false;
    if (mod == 0 && rm == 6) {
        ea = fetch16(cpu);
    } else {
        switch (rm) {
        case 0: ea = (uint16_t)(BX + SI); break;
        case 1: ea = (uint16_t)(BX + DI); break;
        case 2: ea = (uint16_t)(BP + SI); use_ss = true; break;
        case 3: ea = (uint16_t)(BP + DI); use_ss = true; break;
        case 4: ea = SI; break;
        case 5: ea = DI; break;
        case 6: ea = BP; use_ss = true; break;
        case 7: ea = BX; break;
        }
        if (mod == 1) ea = (uint16_t)(ea + (int16_t)(int8_t)fetch8(cpu));
        else if (mod == 2) ea = (uint16_t)(ea + fetch16(cpu));
    }
    m.ea = ea;
    if (seg_ovr >= 0) m.seg = *sreg_ptr(cpu, seg_ovr);
    else m.seg = use_ss ? SS : DS;
    return m;
}

static uint8_t rm_r8(DosCpu *cpu, const ModRm *m) {
    return m->is_reg ? *reg8_ptr(cpu, m->reg) : dos_r8(cpu, m->seg, m->ea);
}
static void rm_w8(DosCpu *cpu, const ModRm *m, uint8_t v) {
    if (m->is_reg) *reg8_ptr(cpu, m->reg) = v;
    else dos_w8(cpu, m->seg, m->ea, v);
}
static uint16_t rm_r16(DosCpu *cpu, const ModRm *m) {
    return m->is_reg ? *reg16_ptr(cpu, m->reg) : dos_r16(cpu, m->seg, m->ea);
}
static void rm_w16(DosCpu *cpu, const ModRm *m, uint16_t v) {
    if (m->is_reg) *reg16_ptr(cpu, m->reg) = v;
    else dos_w16(cpu, m->seg, m->ea, v);
}

static uint8_t alu8(DosCpu *cpu, int op, uint8_t a, uint8_t b) {
    switch (op & 7) {
    case 0: return dos_add8(cpu, a, b);
    case 1: return dos_or8(cpu, a, b);
    case 2: return dos_adc8(cpu, a, b);
    case 3: return dos_sbb8(cpu, a, b);
    case 4: return dos_and8(cpu, a, b);
    case 5: return dos_sub8(cpu, a, b);
    case 6: return dos_xor8(cpu, a, b);
    case 7: (void)dos_sub8(cpu, a, b); return a;
    }
    return a;
}

static uint16_t alu16(DosCpu *cpu, int op, uint16_t a, uint16_t b) {
    switch (op & 7) {
    case 0: return dos_add16(cpu, a, b);
    case 1: return dos_or16(cpu, a, b);
    case 2: return dos_adc16(cpu, a, b);
    case 3: return dos_sbb16(cpu, a, b);
    case 4: return dos_and16(cpu, a, b);
    case 5: return dos_sub16(cpu, a, b);
    case 6: return dos_xor16(cpu, a, b);
    case 7: (void)dos_sub16(cpu, a, b); return a;
    }
    return a;
}

static uint8_t shift8(DosCpu *cpu, int op, uint8_t v, uint8_t cnt) {
    switch (op & 7) {
    case 0: return dos_rol8(cpu, v, cnt);
    case 1: return dos_ror8(cpu, v, cnt);
    case 2: return dos_rcl8(cpu, v, cnt);
    case 3: return dos_rcr8(cpu, v, cnt);
    case 4: return dos_shl8(cpu, v, cnt);
    case 5: return dos_shr8(cpu, v, cnt);
    case 6: return dos_shl8(cpu, v, cnt);
    case 7: return dos_sar8(cpu, v, cnt);
    }
    return v;
}

static uint16_t shift16(DosCpu *cpu, int op, uint16_t v, uint8_t cnt) {
    switch (op & 7) {
    case 0: return dos_rol16(cpu, v, cnt);
    case 1: return dos_ror16(cpu, v, cnt);
    case 2: return dos_rcl16(cpu, v, cnt);
    case 3: return dos_rcr16(cpu, v, cnt);
    case 4: return dos_shl16(cpu, v, cnt);
    case 5: return dos_shr16(cpu, v, cnt);
    case 6: return dos_shl16(cpu, v, cnt);
    case 7: return dos_sar16(cpu, v, cnt);
    }
    return v;
}

static bool eval_cc(const DosCpu *cpu, int cc) {
    bool res = false;
    switch (cc >> 1) {
    case 0: res = CC_O; break;
    case 1: res = CC_B; break;
    case 2: res = CC_E; break;
    case 3: res = CC_BE; break;
    case 4: res = CC_S; break;
    case 5: res = CC_P; break;
    case 6: res = CC_L; break;
    case 7: res = CC_LE; break;
    }
    return (cc & 1) ? !res : res;
}

void dos_interp_run(DosCpu *cpu, uint16_t stop_sp) {
    /* Virtual XMS entry point F000:0100 */
    if (cpu->cs == DOS_XMS_SEG && cpu->ip == DOS_XMS_OFF) {
        dos_xms_call(cpu);
        cpu->ip = dos_pop16(cpu);
        cpu->cs = dos_pop16(cpu);
        return;
    }

    int guard = 0;
    while (!cpu->halted) {
        if (++guard > 5000000) {
            fprintf(stderr, "[interp] Guard limit reached at %04X:%04X\n", cpu->cs, cpu->ip);
            return;
        }

        int seg_ovr = -1;
        int rep = 0; /* 1=repne, 2=rep/repe */
        uint8_t op;
        for (;;) {
            op = fetch8(cpu);
            if (op == 0x26) seg_ovr = 0;      /* ES: */
            else if (op == 0x2E) seg_ovr = 1; /* CS: */
            else if (op == 0x36) seg_ovr = 2; /* SS: */
            else if (op == 0x3E) seg_ovr = 3; /* DS: */
            else if (op == 0xF2) rep = 1;     /* REPNE */
            else if (op == 0xF3) rep = 2;     /* REP/REPE */
            else if (op == 0xF0) continue;    /* LOCK */
            else break;
        }

        uint16_t src_seg = (seg_ovr >= 0) ? *sreg_ptr(cpu, seg_ovr) : DS;

        /* ALU r/m, r and AL/AX, imm (0x00..0x3F) */
        if ((op & 0xC0) == 0x00 && (op & 7) < 6) {
            int alu_op = (op >> 3) & 7;
            int sub = op & 7;
            if (sub == 0) { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); uint8_t r = alu8(cpu, alu_op, rm_r8(cpu, &m), *reg8_ptr(cpu, (b >> 3) & 7)); if (alu_op != 7) rm_w8(cpu, &m, r); }
            else if (sub == 1) { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); uint16_t r = alu16(cpu, alu_op, rm_r16(cpu, &m), *reg16_ptr(cpu, (b >> 3) & 7)); if (alu_op != 7) rm_w16(cpu, &m, r); }
            else if (sub == 2) { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); uint8_t *dst = reg8_ptr(cpu, (b >> 3) & 7); uint8_t r = alu8(cpu, alu_op, *dst, rm_r8(cpu, &m)); if (alu_op != 7) *dst = r; }
            else if (sub == 3) { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); uint16_t *dst = reg16_ptr(cpu, (b >> 3) & 7); uint16_t r = alu16(cpu, alu_op, *dst, rm_r16(cpu, &m)); if (alu_op != 7) *dst = r; }
            else if (sub == 4) { uint8_t imm = fetch8(cpu); uint8_t r = alu8(cpu, alu_op, AL, imm); if (alu_op != 7) AL = r; }
            else if (sub == 5) { uint16_t imm = fetch16(cpu); uint16_t r = alu16(cpu, alu_op, AX, imm); if (alu_op != 7) AX = r; }
            continue;
        }

        switch (op) {
        case 0x06: dos_push16(cpu, ES); break;
        case 0x07: ES = dos_pop16(cpu); break;
        case 0x0E: dos_push16(cpu, CS); break;
        case 0x16: dos_push16(cpu, SS); break;
        case 0x17: SS = dos_pop16(cpu); break;
        case 0x1E: dos_push16(cpu, DS); break;
        case 0x1F: DS = dos_pop16(cpu); break;
        case 0x27: dos_daa(cpu); break;
        case 0x2F: dos_das(cpu); break;
        case 0x37: dos_aaa(cpu); break;
        case 0x3F: dos_aas(cpu); break;

        case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
            *reg16_ptr(cpu, op & 7) = dos_inc16(cpu, *reg16_ptr(cpu, op & 7)); break;
        case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
            *reg16_ptr(cpu, op & 7) = dos_dec16(cpu, *reg16_ptr(cpu, op & 7)); break;
        case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
            dos_push16(cpu, *reg16_ptr(cpu, op & 7)); break;
        case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
            *reg16_ptr(cpu, op & 7) = dos_pop16(cpu); break;
        case 0x60: {
            uint16_t tsp = SP;
            dos_push16(cpu, AX); dos_push16(cpu, CX); dos_push16(cpu, DX); dos_push16(cpu, BX);
            dos_push16(cpu, tsp); dos_push16(cpu, BP); dos_push16(cpu, SI); dos_push16(cpu, DI);
            break;
        }
        case 0x61:
            DI = dos_pop16(cpu); SI = dos_pop16(cpu); BP = dos_pop16(cpu); (void)dos_pop16(cpu);
            BX = dos_pop16(cpu); DX = dos_pop16(cpu); CX = dos_pop16(cpu); AX = dos_pop16(cpu);
            break;
        case 0x68: dos_push16(cpu, fetch16(cpu)); break;
        case 0x6A: dos_push16(cpu, (uint16_t)(int16_t)(int8_t)fetch8(cpu)); break;

        case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
        case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F: {
            int8_t rel = (int8_t)fetch8(cpu);
            if (eval_cc(cpu, op & 0xF)) cpu->ip = (uint16_t)(cpu->ip + rel);
            break;
        }
        case 0x80: case 0x82: {
            uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); uint8_t imm = fetch8(cpu);
            int aop = (b >> 3) & 7; uint8_t r = alu8(cpu, aop, rm_r8(cpu, &m), imm); if (aop != 7) rm_w8(cpu, &m, r);
            break;
        }
        case 0x81: {
            uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); uint16_t imm = fetch16(cpu);
            int aop = (b >> 3) & 7; uint16_t r = alu16(cpu, aop, rm_r16(cpu, &m), imm); if (aop != 7) rm_w16(cpu, &m, r);
            break;
        }
        case 0x83: {
            uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); uint16_t imm = (uint16_t)(int16_t)(int8_t)fetch8(cpu);
            int aop = (b >> 3) & 7; uint16_t r = alu16(cpu, aop, rm_r16(cpu, &m), imm); if (aop != 7) rm_w16(cpu, &m, r);
            break;
        }
        case 0x84: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); (void)dos_and8(cpu, rm_r8(cpu, &m), *reg8_ptr(cpu, (b >> 3) & 7)); break; }
        case 0x85: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); (void)dos_and16(cpu, rm_r16(cpu, &m), *reg16_ptr(cpu, (b >> 3) & 7)); break; }
        case 0x86: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); uint8_t *r = reg8_ptr(cpu, (b >> 3) & 7); uint8_t t = rm_r8(cpu, &m); rm_w8(cpu, &m, *r); *r = t; break; }
        case 0x87: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); uint16_t *r = reg16_ptr(cpu, (b >> 3) & 7); uint16_t t = rm_r16(cpu, &m); rm_w16(cpu, &m, *r); *r = t; break; }
        case 0x88: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); rm_w8(cpu, &m, *reg8_ptr(cpu, (b >> 3) & 7)); break; }
        case 0x89: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); rm_w16(cpu, &m, *reg16_ptr(cpu, (b >> 3) & 7)); break; }
        case 0x8A: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); *reg8_ptr(cpu, (b >> 3) & 7) = rm_r8(cpu, &m); break; }
        case 0x8B: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); *reg16_ptr(cpu, (b >> 3) & 7) = rm_r16(cpu, &m); break; }
        case 0x8C: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); rm_w16(cpu, &m, *sreg_ptr(cpu, (b >> 3) & 3)); break; }
        case 0x8D: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); *reg16_ptr(cpu, (b >> 3) & 7) = m.ea; break; }
        case 0x8E: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); *sreg_ptr(cpu, (b >> 3) & 3) = rm_r16(cpu, &m); break; }
        case 0x8F: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); rm_w16(cpu, &m, dos_pop16(cpu)); break; }

        case 0x90: break;
        case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: {
            uint16_t *r = reg16_ptr(cpu, op & 7); uint16_t t = AX; AX = *r; *r = t; break;
        }
        case 0x98: AX = (uint16_t)(int16_t)(int8_t)AL; break;
        case 0x99: DX = (AX & 0x8000u) ? 0xFFFFu : 0x0000u; break;
        case 0x9A: { /* CALL FAR */
            uint16_t o = fetch16(cpu), s = fetch16(cpu);
            dos_push16(cpu, CS); dos_push16(cpu, cpu->ip);
            CS = s; cpu->ip = o;
            dos_dispatch(cpu, s, o);
            break;
        }
        case 0x9C: dos_push16(cpu, cpu->flags); break;
        case 0x9D: cpu->flags = dos_pop16(cpu); break;
        case 0x9E: cpu->flags = (uint16_t)((cpu->flags & 0xFF00u) | (AH & 0xD5u) | 2u); break;
        case 0x9F: AH = (uint8_t)(cpu->flags & 0xFFu); break;

        case 0xA0: AL = dos_r8(cpu, src_seg, fetch16(cpu)); break;
        case 0xA1: AX = dos_r16(cpu, src_seg, fetch16(cpu)); break;
        case 0xA2: dos_w8(cpu, src_seg, fetch16(cpu), AL); break;
        case 0xA3: dos_w16(cpu, src_seg, fetch16(cpu), AX); break;
        case 0xA4: if (rep) dos_rep_movsb(cpu, src_seg); else dos_movsb(cpu, src_seg); break;
        case 0xA5: if (rep) dos_rep_movsw(cpu, src_seg); else dos_movsw(cpu, src_seg); break;
        case 0xA6: if (rep == 2) dos_repe_cmpsb(cpu, src_seg); else if (rep == 1) dos_repne_cmpsb(cpu, src_seg); else dos_cmpsb(cpu, src_seg); break;
        case 0xA8: (void)dos_and8(cpu, AL, fetch8(cpu)); break;
        case 0xA9: (void)dos_and16(cpu, AX, fetch16(cpu)); break;
        case 0xAA: if (rep) dos_rep_stosb(cpu); else dos_stosb(cpu); break;
        case 0xAB: if (rep) dos_rep_stosw(cpu); else dos_stosw(cpu); break;
        case 0xAC: dos_lodsb(cpu, src_seg); break;
        case 0xAD: dos_lodsw(cpu, src_seg); break;
        case 0xAE: if (rep == 2) dos_repe_scasb(cpu); else if (rep == 1) dos_repne_scasb(cpu); else dos_scasb(cpu); break;
        case 0xAF: dos_scasw(cpu); break;

        case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
            *reg8_ptr(cpu, op & 7) = fetch8(cpu); break;
        case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF:
            *reg16_ptr(cpu, op & 7) = fetch16(cpu); break;

        case 0xC0: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); uint8_t c = fetch8(cpu); rm_w8(cpu, &m, shift8(cpu, (b >> 3) & 7, rm_r8(cpu, &m), c)); break; }
        case 0xC1: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); uint8_t c = fetch8(cpu); rm_w16(cpu, &m, shift16(cpu, (b >> 3) & 7, rm_r16(cpu, &m), c)); break; }
        case 0xC2: { uint16_t imm = fetch16(cpu); cpu->ip = dos_pop16(cpu); SP = (uint16_t)(SP + imm); if ((int16_t)(SP - stop_sp) > 0) return; break; }
        case 0xC3: { cpu->ip = dos_pop16(cpu); if ((int16_t)(SP - stop_sp) > 0) return; break; }
        case 0xC4: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); *reg16_ptr(cpu, (b >> 3) & 7) = dos_r16(cpu, m.seg, m.ea); ES = dos_r16(cpu, m.seg, (uint16_t)(m.ea + 2u)); break; }
        case 0xC5: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); *reg16_ptr(cpu, (b >> 3) & 7) = dos_r16(cpu, m.seg, m.ea); DS = dos_r16(cpu, m.seg, (uint16_t)(m.ea + 2u)); break; }
        case 0xC6: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); rm_w8(cpu, &m, fetch8(cpu)); break; }
        case 0xC7: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); rm_w16(cpu, &m, fetch16(cpu)); break; }
        case 0xCA: { uint16_t imm = fetch16(cpu); cpu->ip = dos_pop16(cpu); CS = dos_pop16(cpu); SP = (uint16_t)(SP + imm); if ((int16_t)(SP - stop_sp) > 0) return; break; }
        case 0xCB: { cpu->ip = dos_pop16(cpu); CS = dos_pop16(cpu); if ((int16_t)(SP - stop_sp) > 0) return; break; }
        case 0xCD: dos_int(cpu, fetch8(cpu)); break;
        case 0xCF: { cpu->ip = dos_pop16(cpu); CS = dos_pop16(cpu); cpu->flags = dos_pop16(cpu); if ((int16_t)(SP - stop_sp) > 0) return; break; }

        case 0xD0: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); rm_w8(cpu, &m, shift8(cpu, (b >> 3) & 7, rm_r8(cpu, &m), 1)); break; }
        case 0xD1: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); rm_w16(cpu, &m, shift16(cpu, (b >> 3) & 7, rm_r16(cpu, &m), 1)); break; }
        case 0xD2: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); rm_w8(cpu, &m, shift8(cpu, (b >> 3) & 7, rm_r8(cpu, &m), CL)); break; }
        case 0xD3: { uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); rm_w16(cpu, &m, shift16(cpu, (b >> 3) & 7, rm_r16(cpu, &m), CL)); break; }
        case 0xD7: AL = dos_r8(cpu, src_seg, (uint16_t)(BX + AL)); break;

        case 0xE0: { int8_t r = (int8_t)fetch8(cpu); if (--CX != 0 && !CC_E) cpu->ip = (uint16_t)(cpu->ip + r); break; }
        case 0xE1: { int8_t r = (int8_t)fetch8(cpu); if (--CX != 0 && CC_E) cpu->ip = (uint16_t)(cpu->ip + r); break; }
        case 0xE2: { int8_t r = (int8_t)fetch8(cpu); if (--CX != 0) cpu->ip = (uint16_t)(cpu->ip + r); break; }
        case 0xE3: { int8_t r = (int8_t)fetch8(cpu); if (CX == 0) cpu->ip = (uint16_t)(cpu->ip + r); break; }
        case 0xE4: AL = dos_io_in8(cpu, fetch8(cpu)); break;
        case 0xE5: AX = dos_io_in16(cpu, fetch8(cpu)); break;
        case 0xE6: dos_io_out8(cpu, fetch8(cpu), AL); break;
        case 0xE7: dos_io_out16(cpu, fetch8(cpu), AX); break;
        case 0xE8: { int16_t rel = (int16_t)fetch16(cpu); dos_push16(cpu, cpu->ip); cpu->ip = (uint16_t)(cpu->ip + rel); break; }
        case 0xE9: { int16_t rel = (int16_t)fetch16(cpu); cpu->ip = (uint16_t)(cpu->ip + rel); break; }
        case 0xEA: { uint16_t o = fetch16(cpu), s = fetch16(cpu); CS = s; cpu->ip = o; break; }
        case 0xEB: { int8_t rel = (int8_t)fetch8(cpu); cpu->ip = (uint16_t)(cpu->ip + rel); break; }
        case 0xEC: AL = dos_io_in8(cpu, DX); break;
        case 0xED: AX = dos_io_in16(cpu, DX); break;
        case 0xEE: dos_io_out8(cpu, DX, AL); break;
        case 0xEF: dos_io_out16(cpu, DX, AX); break;

        case 0xF4: cpu->halted = true; return;
        case 0xF5: cpu->flags ^= FLAG_CF; break;
        case 0xF6: {
            uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); int sub = (b >> 3) & 7;
            if (sub == 0 || sub == 1) (void)dos_and8(cpu, rm_r8(cpu, &m), fetch8(cpu));
            else if (sub == 2) rm_w8(cpu, &m, (uint8_t)~rm_r8(cpu, &m));
            else if (sub == 3) rm_w8(cpu, &m, dos_neg8(cpu, rm_r8(cpu, &m)));
            else if (sub == 4) dos_mul8(cpu, rm_r8(cpu, &m));
            else if (sub == 5) dos_imul8(cpu, rm_r8(cpu, &m));
            else if (sub == 6) dos_div8(cpu, rm_r8(cpu, &m));
            else if (sub == 7) dos_idiv8(cpu, rm_r8(cpu, &m));
            break;
        }
        case 0xF7: {
            uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); int sub = (b >> 3) & 7;
            if (sub == 0 || sub == 1) (void)dos_and16(cpu, rm_r16(cpu, &m), fetch16(cpu));
            else if (sub == 2) rm_w16(cpu, &m, (uint16_t)~rm_r16(cpu, &m));
            else if (sub == 3) rm_w16(cpu, &m, dos_neg16(cpu, rm_r16(cpu, &m)));
            else if (sub == 4) dos_mul16(cpu, rm_r16(cpu, &m));
            else if (sub == 5) dos_imul16(cpu, rm_r16(cpu, &m));
            else if (sub == 6) dos_div16(cpu, rm_r16(cpu, &m));
            else if (sub == 7) dos_idiv16(cpu, rm_r16(cpu, &m));
            break;
        }
        case 0xF8: dos_set_flag(cpu, FLAG_CF, false); break;
        case 0xF9: dos_set_flag(cpu, FLAG_CF, true); break;
        case 0xFA: dos_set_flag(cpu, FLAG_IF, false); break;
        case 0xFB: dos_set_flag(cpu, FLAG_IF, true); dos_check_irq(cpu); break;
        case 0xFC: dos_set_flag(cpu, FLAG_DF, false); break;
        case 0xFD: dos_set_flag(cpu, FLAG_DF, true); break;
        case 0xFE: {
            uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); int sub = (b >> 3) & 7;
            if (sub == 0) rm_w8(cpu, &m, dos_inc8(cpu, rm_r8(cpu, &m)));
            else if (sub == 1) rm_w8(cpu, &m, dos_dec8(cpu, rm_r8(cpu, &m)));
            break;
        }
        case 0xFF: {
            uint8_t b = fetch8(cpu); ModRm m = decode_modrm(cpu, b, seg_ovr); int sub = (b >> 3) & 7;
            if (sub == 0) rm_w16(cpu, &m, dos_inc16(cpu, rm_r16(cpu, &m)));
            else if (sub == 1) rm_w16(cpu, &m, dos_dec16(cpu, rm_r16(cpu, &m)));
            else if (sub == 2) { uint16_t t = rm_r16(cpu, &m); dos_push16(cpu, cpu->ip); cpu->ip = t; }
            else if (sub == 3) { uint16_t o = dos_r16(cpu, m.seg, m.ea), s = dos_r16(cpu, m.seg, (uint16_t)(m.ea + 2u)); dos_push16(cpu, CS); dos_push16(cpu, cpu->ip); CS = s; cpu->ip = o; dos_dispatch(cpu, s, o); }
            else if (sub == 4) { cpu->ip = rm_r16(cpu, &m); }
            else if (sub == 5) { uint16_t o = dos_r16(cpu, m.seg, m.ea), s = dos_r16(cpu, m.seg, (uint16_t)(m.ea + 2u)); CS = s; cpu->ip = o; }
            else if (sub == 6) { dos_push16(cpu, rm_r16(cpu, &m)); }
            break;
        }
        default:
            fprintf(stderr, "[interp] Unhandled opcode 0x%02X at %04X:%04X\n", op, cpu->cs, (uint16_t)(cpu->ip - 1u));
            return;
        }
    }
}
