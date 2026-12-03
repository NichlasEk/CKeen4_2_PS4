#!/usr/bin/env python3
"""
Static 16-bit real-mode x86 -> C99 lifter for unpacked MS-DOS MZ executables (KEEN4E_unpacked.exe).
Uses system libcapstone.so.5 via ctypes (no pip dependencies required).

Usage:
    python3 tools/lift_dos16.py extracted/KEEN4E_unpacked.exe generated/
"""

import ctypes
import re
import struct
import sys
from collections import deque
from pathlib import Path

# ---------------------------------------------------------------------------
# Capstone 5 ctypes wrapper (CS_ARCH_X86, CS_MODE_16)
# ---------------------------------------------------------------------------
CS_ARCH_X86 = 3
CS_MODE_16 = 1 << 1


class CsInsn(ctypes.Structure):
    _fields_ = [
        ("id", ctypes.c_uint),
        ("address", ctypes.c_uint64),
        ("size", ctypes.c_uint16),
        ("bytes", ctypes.c_uint8 * 24),
        ("mnemonic", ctypes.c_char * 32),
        ("op_str", ctypes.c_char * 160),
        ("detail", ctypes.c_void_p),
    ]


class Disasm16:
    def __init__(self):
        for name in ("libcapstone.so.5", "libcapstone.so"):
            try:
                self.lib = ctypes.CDLL(name)
                break
            except OSError:
                continue
        else:
            raise RuntimeError("Could not load libcapstone.so.5 or libcapstone.so")

        self.handle = ctypes.c_size_t()
        rc = self.lib.cs_open(CS_ARCH_X86, CS_MODE_16, ctypes.byref(self.handle))
        if rc != 0:
            raise RuntimeError(f"cs_open failed with error {rc}")

        self.lib.cs_disasm.argtypes = [
            ctypes.c_size_t,
            ctypes.c_char_p,
            ctypes.c_size_t,
            ctypes.c_uint64,
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.POINTER(CsInsn)),
        ]
        self.lib.cs_disasm.restype = ctypes.c_size_t
        self.lib.cs_free.argtypes = [ctypes.POINTER(CsInsn), ctypes.c_size_t]

    def disasm_one(self, img: bytes, seg: int, off: int):
        lin = seg * 16 + off
        if lin < 0 or lin >= len(img):
            return None
        chunk = img[lin : lin + 15]
        insns = ctypes.POINTER(CsInsn)()
        cnt = self.lib.cs_disasm(self.handle, chunk, len(chunk), off, 1, ctypes.byref(insns))
        if cnt == 0:
            return None
        i = insns[0]
        res = (
            i.mnemonic.decode("ascii"),
            i.op_str.decode("ascii"),
            int(i.size),
            bytes(i.bytes[: i.size]),
        )
        self.lib.cs_free(insns, cnt)
        return res


# ---------------------------------------------------------------------------
# Operand parsing & C99 expression emission
# ---------------------------------------------------------------------------
REGS8 = {"al": "AL", "ah": "AH", "bl": "BL", "bh": "BH", "cl": "CL", "ch": "CH", "dl": "DL", "dh": "DH"}
REGS16 = {"ax": "AX", "bx": "BX", "cx": "CX", "dx": "DX", "si": "SI", "di": "DI", "bp": "BP", "sp": "SP"}
SEGS = {"cs": "CS", "ds": "DS", "es": "ES", "ss": "SS"}
JCC_MAP = {
    "jo": "CC_O", "jno": "CC_NO",
    "jb": "CC_B", "jae": "CC_AE",
    "je": "CC_E", "jne": "CC_NE",
    "jbe": "CC_BE", "ja": "CC_A",
    "js": "CC_S", "jns": "CC_NS",
    "jp": "CC_P", "jnp": "CC_NP",
    "jl": "CC_L", "jge": "CC_GE",
    "jle": "CC_LE", "jg": "CC_G",
}

MEM_RE = re.compile(r"^(?:(?:(byte|word|dword)\s+)?ptr\s+)?(?:(cs|ds|es|ss):)?\[(.+)\]$")


def parse_imm(s: str) -> int:
    s = s.strip()
    if s.startswith("-0x"):
        return -int(s[3:], 16)
    if s.startswith("0x"):
        return int(s[2:], 16)
    return int(s, 10)


def parse_ea(expr: str) -> tuple[str, bool]:
    """Parse 16-bit effective address inside [...] -> (C uint16_t expression, uses_bp)."""
    tokens = re.findall(r"[+-]?[^+-]+", expr.replace(" ", ""))
    parts = []
    uses_bp = False
    for tok in tokens:
        sign = ""
        if tok[0] in "+-":
            sign = tok[0]
            body = tok[1:]
        else:
            body = tok
        if body in REGS16:
            if body == "bp":
                uses_bp = True
            parts.append(f"{sign}{REGS16[body]}")
        else:
            val = parse_imm(body) & 0xFFFF
            parts.append(f"{sign}0x{val:04X}u")
    c_expr = "".join(parts)
    if c_expr.startswith("+"):
        c_expr = c_expr[1:]
    return f"(uint16_t)({c_expr})", uses_bp


def parse_operand(op: str, reloc_imm: int | None = None):
    """
    Returns dict:
      kind: 'reg8' | 'reg16' | 'seg' | 'mem' | 'imm' | 'far'
      size: 8 | 16 | 32 | None
      ...
    """
    op = op.strip()
    if op in REGS8:
        return {"kind": "reg8", "size": 8, "c": REGS8[op]}
    if op in REGS16:
        return {"kind": "reg16", "size": 16, "c": REGS16[op]}
    if op in SEGS:
        return {"kind": "seg", "size": 16, "c": SEGS[op]}

    m = MEM_RE.match(op)
    if m:
        sz_str, seg_ovr, inside = m.group(1), m.group(2), m.group(3)
        ea, uses_bp = parse_ea(inside)
        seg = SEGS[seg_ovr] if seg_ovr else ("SS" if uses_bp else "DS")
        sz = {"byte": 8, "word": 16, "dword": 32, None: None}[sz_str]
        return {"kind": "mem", "size": sz, "seg": seg, "ea": ea}

    if ":" in op:
        s_str, o_str = op.split(":", 1)
        return {"kind": "far", "size": 32, "seg": parse_imm(s_str) & 0xFFFF, "off": parse_imm(o_str) & 0xFFFF}

    val = parse_imm(op)
    if reloc_imm is not None and (val & 0xFFFF) == reloc_imm:
        return {"kind": "imm", "size": 16, "val": val & 0xFFFF, "c": f"(uint16_t)(cpu->load_seg + 0x{reloc_imm:04X}u)"}
    return {"kind": "imm", "size": None, "val": val, "c": f"0x{(val & 0xFFFF):04X}u"}


def read_op(op_info: dict, size: int) -> str:
    k = op_info["kind"]
    if k in ("reg8", "reg16", "seg"):
        return op_info["c"]
    if k == "imm":
        if "cpu->load_seg" in op_info["c"]:
            return op_info["c"]
        if size == 8:
            return f"0x{(op_info['val'] & 0xFF):02X}u"
        return f"0x{(op_info['val'] & 0xFFFF):04X}u"
    if k == "mem":
        if size == 8:
            return f"dos_r8(cpu, {op_info['seg']}, {op_info['ea']})"
        return f"dos_r16(cpu, {op_info['seg']}, {op_info['ea']})"
    raise ValueError(f"Cannot read operand {op_info}")


def write_op(op_info: dict, size: int, val_expr: str) -> str:
    k = op_info["kind"]
    if k in ("reg8", "reg16", "seg"):
        return f"{op_info['c']} = {val_expr};"
    if k == "mem":
        if size == 8:
            return f"dos_w8(cpu, {op_info['seg']}, {op_info['ea']}, (uint8_t)({val_expr}));"
        return f"dos_w16(cpu, {op_info['seg']}, {op_info['ea']}, (uint16_t)({val_expr}));"
    raise ValueError(f"Cannot write operand {op_info}")


def infer_size(op0: dict, op1: dict | None = None) -> int:
    if op0["size"] in (8, 16):
        return op0["size"]
    if op1 and op1["size"] in (8, 16):
        return op1["size"]
    return 16


def src_seg_from_prefix(raw_bytes: bytes) -> str:
    for b in raw_bytes[:4]:
        if b == 0x26:
            return "ES"
        if b == 0x2E:
            return "CS"
        if b == 0x36:
            return "SS"
        if b == 0x3E:
            return "DS"
        if b not in (0xF0, 0xF2, 0xF3):
            break
    return "DS"


# ---------------------------------------------------------------------------
# Main Lifter
# ---------------------------------------------------------------------------
CODE_LIMIT_LIN = 0x1DB40  # End of last code segment before embedded text/data


def discover_functions(dis: Disasm16, img: bytes, orig_cs: int, orig_ip: int, relocs: list[tuple[int, int]]):
    func_entries: set[tuple[int, int]] = {(orig_cs, orig_ip)}

    # Seed from relocations: lcall/ljmp targets + far pointers in DGROUP
    for r_off, r_seg in relocs:
        lin = r_seg * 16 + r_off
        if lin + 2 > len(img):
            continue
        tgt_seg = struct.unpack_from("<H", img, lin)[0]
        if tgt_seg * 16 >= CODE_LIMIT_LIN:
            continue
        if lin >= 3 and img[lin - 3] in (0x9A, 0xEA):
            tgt_off = struct.unpack_from("<H", img, lin - 2)[0]
            if tgt_seg * 16 + tgt_off < CODE_LIMIT_LIN:
                func_entries.add((tgt_seg, tgt_off))
        elif lin >= 0x2DBF0 and lin >= 2:
            tgt_off = struct.unpack_from("<H", img, lin - 2)[0]
            if tgt_seg * 16 + tgt_off < CODE_LIMIT_LIN:
                # Filter obvious non-code pointers by checking first instruction decodes cleanly
                r = dis.disasm_one(img, tgt_seg, tgt_off)
                if r and r[0] not in ("outsb", "outsw", "outsd", "insb", "insw", "arpl", "bound", "hlt", "int3"):
                    func_entries.add((tgt_seg, tgt_off))

    # Iteratively discover all direct call / lcall targets
    discovered: set[tuple[int, int]] = set()
    q_funcs = deque(sorted(func_entries))
    all_funcs: dict[tuple[int, int], dict[int, tuple]] = {}

    TERM = {"ret", "retf", "iret", "jmp", "ljmp", "hlt"}
    BRANCHES = set(JCC_MAP.keys()) | {"jcxz", "loop", "loope", "loopne"}

    while q_funcs:
        entry = q_funcs.popleft()
        if entry in discovered:
            continue
        discovered.add(entry)
        f_seg, f_off = entry

        insns: dict[int, tuple] = {}
        bq = deque([f_off])
        while bq:
            off = bq.popleft()
            if off in insns:
                continue
            lin = f_seg * 16 + off
            if lin < 0 or lin >= CODE_LIMIT_LIN:
                continue
            r = dis.disasm_one(img, f_seg, off)
            if not r:
                continue
            mnem, op_str, sz, raw_b = r
            insns[off] = (mnem, op_str, sz, raw_b)

            if mnem == "call":
                if op_str.startswith("0x"):
                    tgt = int(op_str, 16) & 0xFFFF
                    if (f_seg, tgt) not in discovered:
                        func_entries.add((f_seg, tgt))
                        q_funcs.append((f_seg, tgt))
            elif mnem in ("lcall", "ljmp"):
                if "[" not in op_str:
                    sep = ":" if ":" in op_str else ("," if "," in op_str else None)
                    if sep:
                        s_s, o_s = op_str.split(sep, 1)
                        t_seg, t_off = int(s_s.strip(), 16) & 0xFFFF, int(o_s.strip(), 16) & 0xFFFF
                        if t_seg * 16 + t_off < CODE_LIMIT_LIN and (t_seg, t_off) not in discovered:
                            func_entries.add((t_seg, t_off))
                            q_funcs.append((t_seg, t_off))
            elif mnem == "jmp":
                if op_str.startswith("0x"):
                    tgt = int(op_str, 16) & 0xFFFF
                    # Tail call if it jumps to another known function entry (not self)
                    if (f_seg, tgt) not in func_entries or tgt == f_off:
                        bq.append(tgt)
            elif mnem in BRANCHES:
                if op_str.startswith("0x"):
                    tgt = int(op_str, 16) & 0xFFFF
                    bq.append(tgt)

            if mnem not in TERM:
                next_off = (off + sz) & 0xFFFF
                # Don't fall through into another known function entry unless it's already in our CFG
                if (f_seg, next_off) not in func_entries or next_off == f_off:
                    bq.append(next_off)

        if insns:
            all_funcs[entry] = insns

    return all_funcs, func_entries


def emit_function(
    entry: tuple[int, int],
    insns: dict[int, tuple],
    func_entries: set[tuple[int, int]],
    reloc_lins: dict[int, int],
    unsupported: dict[str, int],
) -> str:
    f_seg, f_off = entry
    fn_name = f"fn_{f_seg:04X}_{f_off:04X}"
    lines = [f"void {fn_name}(DosCpu *cpu) {{"]

    # Collect local jump targets so we only emit needed labels
    local_labels: set[int] = set()
    for off, (mnem, op_str, sz, raw_b) in insns.items():
        if mnem in JCC_MAP or mnem in ("jmp", "jcxz", "loop", "loope", "loopne"):
            if op_str.startswith("0x"):
                tgt = int(op_str, 16) & 0xFFFF
                if tgt in insns and not (mnem == "jmp" and (f_seg, tgt) in func_entries and tgt != f_off):
                    local_labels.add(tgt)

    if f_off != min(insns.keys()):
        lines.append(f"    goto L_{f_off:04X};")
        local_labels.add(f_off)

    sorted_offs = sorted(insns.keys())
    for idx, off in enumerate(sorted_offs):
        mnem, op_str, sz, raw_b = insns[off]
        lin = f_seg * 16 + off
        next_off = (off + sz) & 0xFFFF

        # Check if this instruction has a relocated 16-bit immediate
        reloc_imm = None
        for r_off in range(lin, lin + sz):
            if r_off in reloc_lins:
                reloc_imm = reloc_lins[r_off]
                break

        if off in local_labels:
            lines.append(f"L_{off:04X}:")

        ops = [x.strip() for x in op_str.split(",")] if op_str else []
        comment = f"/* {f_seg:04X}:{off:04X}  {mnem} {op_str} */"

        stmt = emit_insn(f_seg, off, next_off, mnem, ops, raw_b, insns, func_entries, f_off, reloc_imm, unsupported)
        lines.append(f"    {stmt} {comment}")

        # If next instruction in sorted order isn't next_off and current instruction falls through
        if mnem not in ("ret", "retf", "iret", "jmp", "ljmp", "hlt"):
            if idx + 1 < len(sorted_offs) and sorted_offs[idx + 1] != next_off:
                if next_off in insns:
                    lines.append(f"    goto L_{next_off:04X};")
                elif (f_seg, next_off) in func_entries:
                    lines.append(f"    fn_{f_seg:04X}_{next_off:04X}(cpu); return;")
                else:
                    lines.append(f"    dos_dispatch(cpu, CS, 0x{next_off:04X}u); return;")
            elif idx + 1 == len(sorted_offs):
                if next_off in insns:
                    lines.append(f"    goto L_{next_off:04X};")
                elif (f_seg, next_off) in func_entries:
                    lines.append(f"    fn_{f_seg:04X}_{next_off:04X}(cpu); return;")
                else:
                    lines.append(f"    dos_dispatch(cpu, CS, 0x{next_off:04X}u); return;")

    lines.append("}")
    return "\n".join(lines)


def emit_insn(
    f_seg: int,
    off: int,
    next_off: int,
    mnem: str,
    ops: list[str],
    raw_b: bytes,
    insns: dict[int, tuple],
    func_entries: set[tuple[int, int]],
    f_off: int,
    reloc_imm: int | None,
    unsupported: dict[str, int],
) -> str:
    # Control flow
    if mnem in JCC_MAP:
        tgt = parse_imm(ops[0]) & 0xFFFF
        if tgt in insns:
            if tgt <= off:
                return f"if ({JCC_MAP[mnem]}) {{ dos_tick(cpu); if (cpu->halted) return; goto L_{tgt:04X}; }}"
            return f"if ({JCC_MAP[mnem]}) goto L_{tgt:04X};"
        return f"if ({JCC_MAP[mnem]}) {{ dos_dispatch(cpu, CS, 0x{tgt:04X}u); return; }}"

    if mnem == "jcxz":
        tgt = parse_imm(ops[0]) & 0xFFFF
        if tgt in insns:
            if tgt <= off:
                return f"if (CX == 0) {{ dos_tick(cpu); if (cpu->halted) return; goto L_{tgt:04X}; }}"
            return f"if (CX == 0) goto L_{tgt:04X};"
        return f"if (CX == 0) {{ dos_dispatch(cpu, CS, 0x{tgt:04X}u); return; }}"

    if mnem == "loop":
        tgt = parse_imm(ops[0]) & 0xFFFF
        if tgt in insns:
            if tgt <= off:
                return f"if (--CX != 0) {{ dos_tick(cpu); if (cpu->halted) return; goto L_{tgt:04X}; }}"
            return f"if (--CX != 0) goto L_{tgt:04X};"
        return f"if (--CX != 0) {{ dos_dispatch(cpu, CS, 0x{tgt:04X}u); return; }}"

    if mnem == "loope":
        tgt = parse_imm(ops[0]) & 0xFFFF
        return f"if (--CX != 0 && CC_E) {{ dos_tick(cpu); if (cpu->halted) return; goto L_{tgt:04X}; }}"

    if mnem == "loopne":
        tgt = parse_imm(ops[0]) & 0xFFFF
        return f"if (--CX != 0 && CC_NE) {{ dos_tick(cpu); if (cpu->halted) return; goto L_{tgt:04X}; }}"

    if mnem == "jmp":
        if ops[0].startswith("0x"):
            tgt = parse_imm(ops[0]) & 0xFFFF
            if (f_seg, tgt) in func_entries and tgt != f_off:
                return f"cpu->ip = 0x{tgt:04X}u; fn_{f_seg:04X}_{tgt:04X}(cpu); return;"
            if tgt in insns:
                if tgt <= off:
                    return f"dos_tick(cpu); if (cpu->halted) return; goto L_{tgt:04X};"
                return f"goto L_{tgt:04X};"
            return f"dos_dispatch(cpu, CS, 0x{tgt:04X}u); return;"
        op0 = parse_operand(ops[0])
        return f"{{ uint16_t _t = {read_op(op0, 16)}; cpu->ip = _t; dos_dispatch(cpu, CS, _t); return; }}"

    if mnem == "ljmp":
        if len(ops) == 2 or (":" in ops[0] and "[" not in ops[0]):
            if len(ops) == 2:
                ts, to = parse_imm(ops[0]) & 0xFFFF, parse_imm(ops[1]) & 0xFFFF
            else:
                s_s, o_s = ops[0].split(":", 1)
                ts, to = parse_imm(s_s) & 0xFFFF, parse_imm(o_s) & 0xFFFF
            if (ts, to) in func_entries:
                return f"CS = (uint16_t)(cpu->load_seg + 0x{ts:04X}u); cpu->ip = 0x{to:04X}u; fn_{ts:04X}_{to:04X}(cpu); return;"
            return f"{{ uint16_t _s = (uint16_t)(cpu->load_seg + 0x{ts:04X}u); CS = _s; cpu->ip = 0x{to:04X}u; dos_dispatch(cpu, _s, 0x{to:04X}u); return; }}"
        op0 = parse_operand(ops[0])
        return (
            f"{{ uint16_t _ea = {op0['ea']}; uint16_t _o = dos_r16(cpu, {op0['seg']}, _ea); "
            f"uint16_t _s = dos_r16(cpu, {op0['seg']}, (uint16_t)(_ea + 2u)); "
            f"CS = _s; cpu->ip = _o; dos_dispatch(cpu, _s, _o); return; }}"
        )

    if mnem == "call":
        if ops[0].startswith("0x"):
            tgt = parse_imm(ops[0]) & 0xFFFF
            if (f_seg, tgt) in func_entries:
                return f"dos_push16(cpu, 0x{next_off:04X}u); cpu->ip = 0x{tgt:04X}u; fn_{f_seg:04X}_{tgt:04X}(cpu);"
            return f"dos_push16(cpu, 0x{next_off:04X}u); cpu->ip = 0x{tgt:04X}u; dos_dispatch(cpu, CS, 0x{tgt:04X}u);"
        op0 = parse_operand(ops[0])
        return f"{{ uint16_t _t = {read_op(op0, 16)}; dos_push16(cpu, 0x{next_off:04X}u); cpu->ip = _t; dos_dispatch(cpu, CS, _t); }}"

    if mnem == "lcall":
        if len(ops) == 2 or (":" in ops[0] and "[" not in ops[0]):
            if len(ops) == 2:
                ts, to = parse_imm(ops[0]) & 0xFFFF, parse_imm(ops[1]) & 0xFFFF
            else:
                s_s, o_s = ops[0].split(":", 1)
                ts, to = parse_imm(s_s) & 0xFFFF, parse_imm(o_s) & 0xFFFF
            if (ts, to) in func_entries:
                return (
                    f"dos_push16(cpu, CS); dos_push16(cpu, 0x{next_off:04X}u); "
                    f"CS = (uint16_t)(cpu->load_seg + 0x{ts:04X}u); cpu->ip = 0x{to:04X}u; fn_{ts:04X}_{to:04X}(cpu);"
                )
            return (
                f"{{ uint16_t _s = (uint16_t)(cpu->load_seg + 0x{ts:04X}u); "
                f"dos_push16(cpu, CS); dos_push16(cpu, 0x{next_off:04X}u); "
                f"CS = _s; cpu->ip = 0x{to:04X}u; dos_dispatch(cpu, _s, 0x{to:04X}u); }}"
            )
        op0 = parse_operand(ops[0])
        return (
            f"{{ uint16_t _ea = {op0['ea']}; uint16_t _o = dos_r16(cpu, {op0['seg']}, _ea); "
            f"uint16_t _s = dos_r16(cpu, {op0['seg']}, (uint16_t)(_ea + 2u)); "
            f"dos_push16(cpu, CS); dos_push16(cpu, 0x{next_off:04X}u); "
            f"CS = _s; cpu->ip = _o; dos_dispatch(cpu, _s, _o); }}"
        )

    if mnem == "ret":
        if ops:
            imm = parse_imm(ops[0]) & 0xFFFF
            return f"cpu->ip = dos_pop16(cpu); SP = (uint16_t)(SP + 0x{imm:04X}u); return;"
        return "cpu->ip = dos_pop16(cpu); return;"

    if mnem == "retf":
        if ops:
            imm = parse_imm(ops[0]) & 0xFFFF
            return f"cpu->ip = dos_pop16(cpu); CS = dos_pop16(cpu); SP = (uint16_t)(SP + 0x{imm:04X}u); return;"
        return "cpu->ip = dos_pop16(cpu); CS = dos_pop16(cpu); return;"

    if mnem == "iret":
        return "cpu->ip = dos_pop16(cpu); CS = dos_pop16(cpu); cpu->flags = dos_pop16(cpu); return;"

    # Data movement
    if mnem == "mov":
        o0 = parse_operand(ops[0])
        o1 = parse_operand(ops[1], reloc_imm=reloc_imm)
        sz = infer_size(o0, o1)
        return write_op(o0, sz, read_op(o1, sz))

    if mnem == "xchg":
        o0 = parse_operand(ops[0])
        o1 = parse_operand(ops[1])
        sz = infer_size(o0, o1)
        ty = "uint8_t" if sz == 8 else "uint16_t"
        return f"{{ {ty} _a = {read_op(o0, sz)}, _b = {read_op(o1, sz)}; {write_op(o0, sz, '_b')} {write_op(o1, sz, '_a')} }}"

    if mnem == "push":
        o0 = parse_operand(ops[0], reloc_imm=reloc_imm)
        return f"dos_push16(cpu, {read_op(o0, 16)});"

    if mnem == "pop":
        o0 = parse_operand(ops[0])
        return write_op(o0, 16, "dos_pop16(cpu)")

    if mnem == "pushf":
        return "dos_push16(cpu, cpu->flags);"

    if mnem == "popf":
        return "cpu->flags = dos_pop16(cpu);"

    if mnem in ("pushaw", "pusha"):
        return "{ uint16_t _sp = SP; dos_push16(cpu, AX); dos_push16(cpu, CX); dos_push16(cpu, DX); dos_push16(cpu, BX); dos_push16(cpu, _sp); dos_push16(cpu, BP); dos_push16(cpu, SI); dos_push16(cpu, DI); }"

    if mnem in ("popaw", "popa"):
        return "{ DI = dos_pop16(cpu); SI = dos_pop16(cpu); BP = dos_pop16(cpu); (void)dos_pop16(cpu); BX = dos_pop16(cpu); DX = dos_pop16(cpu); CX = dos_pop16(cpu); AX = dos_pop16(cpu); }"

    if mnem == "lea":
        o0 = parse_operand(ops[0])
        o1 = parse_operand(ops[1])
        return write_op(o0, 16, o1["ea"])

    if mnem in ("les", "lds"):
        o0 = parse_operand(ops[0])
        o1 = parse_operand(ops[1])
        seg_dst = "ES" if mnem == "les" else "DS"
        return (
            f"{{ uint16_t _ea = {o1['ea']}; uint16_t _s = {o1['seg']}; "
            f"{write_op(o0, 16, 'dos_r16(cpu, _s, _ea)')} {seg_dst} = dos_r16(cpu, _s, (uint16_t)(_ea + 2u)); }}"
        )

    if mnem in ("cbw", "cwde"):
        return "AX = (uint16_t)(int16_t)(int8_t)AL;"

    if mnem in ("cwd", "cdq"):
        return "DX = (AX & 0x8000u) ? 0xFFFFu : 0x0000u;"

    # Binary ALU ops
    if mnem in ("add", "adc", "sub", "sbb", "and", "or", "xor"):
        o0 = parse_operand(ops[0])
        o1 = parse_operand(ops[1], reloc_imm=reloc_imm)
        sz = infer_size(o0, o1)
        fn = f"dos_{mnem}{sz}"
        return write_op(o0, sz, f"{fn}(cpu, {read_op(o0, sz)}, {read_op(o1, sz)})")

    if mnem == "cmp":
        o0 = parse_operand(ops[0])
        o1 = parse_operand(ops[1], reloc_imm=reloc_imm)
        sz = infer_size(o0, o1)
        return f"(void)dos_sub{sz}(cpu, {read_op(o0, sz)}, {read_op(o1, sz)});"

    if mnem == "test":
        o0 = parse_operand(ops[0])
        o1 = parse_operand(ops[1], reloc_imm=reloc_imm)
        sz = infer_size(o0, o1)
        return f"(void)dos_and{sz}(cpu, {read_op(o0, sz)}, {read_op(o1, sz)});"

    if mnem in ("inc", "dec", "neg"):
        o0 = parse_operand(ops[0])
        sz = infer_size(o0)
        return write_op(o0, sz, f"dos_{mnem}{sz}(cpu, {read_op(o0, sz)})")

    if mnem == "not":
        o0 = parse_operand(ops[0])
        sz = infer_size(o0)
        mask = "0xFFu" if sz == 8 else "0xFFFFu"
        return write_op(o0, sz, f"(~{read_op(o0, sz)} & {mask})")

    # Shifts / rotates
    if mnem in ("shl", "sal", "shr", "sar", "rol", "ror", "rcl", "rcr"):
        o0 = parse_operand(ops[0])
        o1 = parse_operand(ops[1]) if len(ops) > 1 else {"kind": "imm", "size": 8, "val": 1, "c": "1"}
        sz = infer_size(o0)
        base_m = "shl" if mnem == "sal" else mnem
        return write_op(o0, sz, f"dos_{base_m}{sz}(cpu, {read_op(o0, sz)}, (uint8_t)({read_op(o1, 8)}))")

    # Mul / Div
    if mnem in ("mul", "div", "idiv"):
        o0 = parse_operand(ops[0])
        sz = infer_size(o0)
        return f"dos_{mnem}{sz}(cpu, {read_op(o0, sz)});"

    if mnem == "imul":
        if len(ops) == 1:
            o0 = parse_operand(ops[0])
            sz = infer_size(o0)
            return f"dos_imul{sz}(cpu, {read_op(o0, sz)});"
        if len(ops) == 2:
            o0 = parse_operand(ops[0])
            o1 = parse_operand(ops[1])
            return write_op(o0, 16, f"dos_imul16_2(cpu, {read_op(o0, 16)}, {read_op(o1, 16)})")
        if len(ops) == 3:
            o0 = parse_operand(ops[0])
            o1 = parse_operand(ops[1])
            o2 = parse_operand(ops[2])
            return write_op(o0, 16, f"dos_imul16_2(cpu, {read_op(o1, 16)}, {read_op(o2, 16)})")

    # Flags
    if mnem == "clc": return "dos_set_flag(cpu, FLAG_CF, false);"
    if mnem == "stc": return "dos_set_flag(cpu, FLAG_CF, true);"
    if mnem == "cmc": return "cpu->flags ^= FLAG_CF;"
    if mnem == "cld": return "dos_set_flag(cpu, FLAG_DF, false);"
    if mnem == "std": return "dos_set_flag(cpu, FLAG_DF, true);"
    if mnem == "cli": return "dos_set_flag(cpu, FLAG_IF, false);"
    if mnem == "sti": return "dos_set_flag(cpu, FLAG_IF, true); dos_check_irq(cpu);"
    if mnem == "sahf": return "cpu->flags = (uint16_t)((cpu->flags & 0xFF00u) | (AH & 0xD5u) | 2u);"
    if mnem == "lahf": return "AH = (uint8_t)(cpu->flags & 0xFFu);"
    if mnem == "nop": return "(void)0;"
    if mnem == "hlt": return "cpu->halted = true; return;"

    # BCD
    if mnem in ("daa", "das", "aaa", "aas"):
        return f"dos_{mnem}(cpu);"

    # String ops
    sseg = src_seg_from_prefix(raw_b)
    if mnem == "movsb": return f"dos_movsb(cpu, {sseg});"
    if mnem == "movsw": return f"dos_movsw(cpu, {sseg});"
    if mnem == "rep movsb": return f"dos_rep_movsb(cpu, {sseg});"
    if mnem == "rep movsw": return f"dos_rep_movsw(cpu, {sseg});"
    if mnem == "stosb": return "dos_stosb(cpu);"
    if mnem == "stosw": return "dos_stosw(cpu);"
    if mnem == "rep stosb": return "dos_rep_stosb(cpu);"
    if mnem == "rep stosw": return "dos_rep_stosw(cpu);"
    if mnem == "lodsb": return f"dos_lodsb(cpu, {sseg});"
    if mnem == "lodsw": return f"dos_lodsw(cpu, {sseg});"
    if mnem == "scasb": return "dos_scasb(cpu);"
    if mnem == "scasw": return "dos_scasw(cpu);"
    if mnem == "repe scasb": return "dos_repe_scasb(cpu);"
    if mnem == "repne scasb": return "dos_repne_scasb(cpu);"
    if mnem == "cmpsb": return f"dos_cmpsb(cpu, {sseg});"
    if mnem == "cmpsw": return f"dos_cmpsw(cpu, {sseg});"
    if mnem == "repe cmpsb": return f"dos_repe_cmpsb(cpu, {sseg});"
    if mnem == "repne cmpsb": return f"dos_repne_cmpsb(cpu, {sseg});"

    # Port I/O
    if mnem == "in":
        o0 = parse_operand(ops[0])
        o1 = parse_operand(ops[1])
        sz = infer_size(o0)
        port_expr = read_op(o1, 16) if o1["kind"] == "reg16" else f"0x{(o1['val'] & 0xFF):02X}u"
        return write_op(o0, sz, f"dos_io_in{sz}(cpu, {port_expr})")

    if mnem == "out":
        o0 = parse_operand(ops[0])
        o1 = parse_operand(ops[1])
        sz = infer_size(o1)
        port_expr = read_op(o0, 16) if o0["kind"] == "reg16" else f"0x{(o0['val'] & 0xFF):02X}u"
        return f"dos_io_out{sz}(cpu, {port_expr}, {read_op(o1, sz)});"

    # Interrupts
    if mnem == "int":
        num = parse_imm(ops[0]) & 0xFF
        return f"dos_int(cpu, 0x{num:02X}u);"

    if mnem == "int3":
        return "dos_int(cpu, 0x03u);"

    if mnem == "xlatb":
        return f"AL = dos_r8(cpu, {sseg}, (uint16_t)(BX + AL));"

    # Rare/data-in-code instructions: safely trap or ignore
    unsupported[mnem] = unsupported.get(mnem, 0) + 1
    return f"(void)0; /* UNSUPPORTED: {mnem} */"


def main() -> int:
    if len(sys.argv) != 3:
        print(f"Usage: {sys.argv[0]} <unpacked.exe> <out_dir>", file=sys.stderr)
        return 1

    exe_path = Path(sys.argv[1])
    out_dir = Path(sys.argv[2])
    out_dir.mkdir(parents=True, exist_ok=True)

    raw = exe_path.read_bytes()
    hdr = struct.unpack_from("<14H", raw, 0)
    nrelocs, hdr_para, min_alloc, max_alloc, orig_ss, orig_sp, _csum, orig_ip, orig_cs, reloc_off = (
        hdr[3], hdr[4], hdr[5], hdr[6], hdr[7], hdr[8], hdr[9], hdr[10], hdr[11], hdr[12]
    )
    hdr_size = hdr_para * 16
    img = raw[hdr_size:]
    relocs = [struct.unpack_from("<HH", raw, reloc_off + i * 4) for i in range(nrelocs)]

    # Map linear address -> original 16-bit relocated value
    reloc_lins: dict[int, int] = {}
    for r_off, r_seg in relocs:
        lin = r_seg * 16 + r_off
        if lin + 2 <= len(img):
            reloc_lins[lin] = struct.unpack_from("<H", img, lin)[0]

    dis = Disasm16()
    all_funcs, func_entries = discover_functions(dis, img, orig_cs, orig_ip, relocs)
    sorted_entries = sorted(all_funcs.keys())
    total_insns = sum(len(v) for v in all_funcs.values())
    print(f"Discovered {len(sorted_entries)} functions, {total_insns} instructions")

    # 1. Write relocs.h
    reloc_lines = [
        "#ifndef KEEN4_RELOCS_H",
        "#define KEEN4_RELOCS_H",
        "#include <stdint.h>",
        f"#define KEEN4_HDR_SIZE   {hdr_size}u",
        f"#define KEEN4_IMAGE_SIZE {len(img)}u",
        f"#define KEEN4_ORIG_CS    0x{orig_cs:04X}u",
        f"#define KEEN4_ORIG_IP    0x{orig_ip:04X}u",
        f"#define KEEN4_ORIG_SS    0x{orig_ss:04X}u",
        f"#define KEEN4_ORIG_SP    0x{orig_sp:04X}u",
        f"#define KEEN4_MIN_ALLOC  0x{min_alloc:04X}u",
        f"#define KEEN4_NUM_RELOCS {len(relocs)}u",
        "typedef struct { uint16_t off; uint16_t seg; } MzReloc;",
        "static const MzReloc keen4_relocs[KEEN4_NUM_RELOCS] = {",
    ]
    for i in range(0, len(relocs), 8):
        chunk = ", ".join(f"{{0x{o:04X}u,0x{s:04X}u}}" for o, s in relocs[i : i + 8])
        reloc_lines.append(f"    {chunk},")
    reloc_lines.append("};")
    reloc_lines.append("#endif")
    (out_dir / "relocs.h").write_text("\n".join(reloc_lines) + "\n")

    # 2. Write funcs.h
    func_decls = [
        "#ifndef KEEN4_FUNCS_H",
        "#define KEEN4_FUNCS_H",
        '#include "dos_cpu.h"',
    ]
    for s, o in sorted_entries:
        func_decls.append(f"void fn_{s:04X}_{o:04X}(DosCpu *cpu);")
    func_decls.append("#endif")
    (out_dir / "funcs.h").write_text("\n".join(func_decls) + "\n")

    # 3. Write chunk_*.c files
    CHUNK_SIZE = 64
    chunk_files = []
    unsupported: dict[str, int] = {}
    for c_idx in range(0, len(sorted_entries), CHUNK_SIZE):
        batch = sorted_entries[c_idx : c_idx + CHUNK_SIZE]
        c_name = f"chunk_{c_idx // CHUNK_SIZE:02d}.c"
        chunk_files.append(c_name)
        body = ['#include "dos_cpu.h"', '#include "funcs.h"', ""]
        for entry in batch:
            body.append(emit_function(entry, all_funcs[entry], func_entries, reloc_lins, unsupported))
            body.append("")
        (out_dir / c_name).write_text("\n".join(body))

    # 4. Write dispatch.c
    disp = [
        '#include "dos_cpu.h"',
        '#include "funcs.h"',
        "",
        "void dos_dispatch(DosCpu *cpu, uint16_t seg, uint16_t off) {",
        "    if (seg >= cpu->load_seg) {",
        "        uint32_t key = ((uint32_t)(uint16_t)(seg - cpu->load_seg) << 16) | (uint32_t)off;",
        "        switch (key) {",
    ]
    for s, o in sorted_entries:
        disp.append(f"            case 0x{s:04X}{o:04X}u: fn_{s:04X}_{o:04X}(cpu); return;")
    disp.extend([
        "            default: break;",
        "        }",
        "    }",
        "    /* Fallback to 16-bit interpreter (compiled scalers, indirect/dynamic code) */",
        "    cpu->cs = seg;",
        "    cpu->ip = off;",
        "    dos_interp_run(cpu, cpu->sp);",
        "}",
        "",
    ])
    (out_dir / "dispatch.c").write_text("\n".join(disp))

    # 5. Write chunks.cmake
    cmake_lines = ["set(GENERATED_SOURCES"]
    for cf in chunk_files:
        cmake_lines.append(f"    ${{CMAKE_SOURCE_DIR}}/generated/{cf}")
    cmake_lines.append("    ${CMAKE_SOURCE_DIR}/generated/dispatch.c")
    cmake_lines.append(")")
    (out_dir / "chunks.cmake").write_text("\n".join(cmake_lines) + "\n")

    print(f"Generated {len(chunk_files)} chunk files + dispatch.c + funcs.h + relocs.h in {out_dir}")
    if unsupported:
        print("Unsupported/skipped mnemonics (likely data-in-code):", unsupported)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
