#!/usr/bin/env python3
"""
Clean-room LZEXE v0.91 unpacker for MS-DOS MZ executables (e.g. KEEN4E.EXE).

Usage:
    python3 tools/unlzexe.py data/CKeen4/KEEN4E.EXE extracted/KEEN4E_unpacked.exe
"""

import os
import struct
import sys
from pathlib import Path


class BitStream:
    """LZEXE 16-bit little-endian LSB-first bitstream reader."""

    def __init__(self, data: bytes, pos: int = 0):
        self.data = data
        self.pos = pos
        self.bits = self._read_u16()
        self.count = 16

    def _read_u16(self) -> int:
        val = struct.unpack_from("<H", self.data, self.pos)[0]
        self.pos += 2
        return val

    def read_u8(self) -> int:
        val = self.data[self.pos]
        self.pos += 1
        return val

    def read_u16(self) -> int:
        return self._read_u16()

    def get_bit(self) -> int:
        bit = self.bits & 1
        self.bits >>= 1
        self.count -= 1
        if self.count == 0:
            self.bits = self._read_u16()
            self.count = 16
        return bit


def decompress_lz91(comp_data: bytes) -> bytes:
    bs = BitStream(comp_data, 0)
    out = bytearray()

    while True:
        if bs.get_bit():
            # Literal byte
            out.append(bs.read_u8())
            continue

        if not bs.get_bit():
            # Short match: 2-bit length + 2 (2..5), 8-bit negative distance (-256..-1)
            length = (bs.get_bit() << 1) | bs.get_bit()
            length += 2
            span = bs.read_u8() - 256
        else:
            # Long match or control code
            word = bs.read_u16()
            lo = word & 0xFF
            hi = (word >> 8) & 0xFF
            span = ((hi >> 3) | 0xE0) << 8 | lo
            span -= 0x10000  # signed -8192..-1
            len_bits = hi & 0x07
            if len_bits != 0:
                length = len_bits + 2
            else:
                extra = bs.read_u8()
                if extra == 0:
                    # End of compressed stream
                    break
                if extra == 1:
                    # Segment normalization marker (no-op in flat buffer)
                    continue
                length = extra + 1

        src = len(out) + span
        if src < 0:
            raise ValueError(f"Invalid back-reference: out_len={len(out)}, span={span}")
        for _ in range(length):
            out.append(out[src])
            src += 1

    return bytes(out)


def decode_relocs_lz91(data: bytes, offset: int) -> list[tuple[int, int]]:
    relocs: list[tuple[int, int]] = []
    pos = offset
    seg = 0
    off = 0

    while True:
        b = data[pos]
        pos += 1
        if b != 0:
            off += b
            seg = (seg + (off >> 4)) & 0xFFFF
            off &= 0x0F
            relocs.append((off, seg))
        else:
            w = struct.unpack_from("<H", data, pos)[0]
            pos += 2
            if w == 0:
                seg = (seg + 0x0FFF) & 0xFFFF
            elif w == 1:
                break
            else:
                off += w
                seg = (seg + (off >> 4)) & 0xFFFF
                off &= 0x0F
                relocs.append((off, seg))

    return relocs


def unpack_lzexe(src_path: Path, dst_path: Path) -> dict:
    raw = src_path.read_bytes()
    if len(raw) < 0x20 or raw[:2] != b"MZ":
        raise ValueError("Not a valid MZ executable")

    (
        _sig,
        last_page,
        pages,
        _relocs,
        hdr_para,
        min_alloc,
        max_alloc,
        _ss,
        _sp,
        _csum,
        ip,
        cs,
        reloc_off,
        _ovl,
    ) = struct.unpack_from("<14H", raw, 0)

    if reloc_off != 0x1C or raw[0x1C:0x20] != b"LZ91":
        raise ValueError(
            f"Unsupported packer signature (reloc_off={reloc_off:#x}, sig={raw[0x1C:0x20]!r}); expected LZ91"
        )

    info_off = (hdr_para + cs) * 16
    orig_ip, orig_cs, orig_sp, orig_ss, comp_para, inc_para, decomp_size = struct.unpack_from(
        "<7H", raw, info_off
    )

    comp_start = hdr_para * 16
    comp_end = comp_start + comp_para * 16
    image = decompress_lz91(raw[comp_start:comp_end])
    relocs = decode_relocs_lz91(raw, info_off + 0x158)

    # Build unpacked MZ header (512-byte aligned header size)
    raw_hdr_len = 0x1C + len(relocs) * 4
    out_hdr_len = (raw_hdr_len + 0x1FF) & ~0x1FF
    out_hdr_para = out_hdr_len // 16

    total_size = out_hdr_len + len(image)
    out_last_page = total_size % 512
    out_pages = (total_size + 511) // 512

    # Estimate original min_alloc from packed memory footprint
    packed_img_size = (pages - (1 if last_page else 0)) * 512 + last_page - hdr_para * 16
    packed_total_para = ((packed_img_size + 15) // 16) + min_alloc
    unpacked_img_para = (len(image) + 15) // 16
    out_min_alloc = max(0, packed_total_para - unpacked_img_para)

    header = bytearray(out_hdr_len)
    struct.pack_into(
        "<2s13H",
        header,
        0,
        b"MZ",
        out_last_page,
        out_pages,
        len(relocs),
        out_hdr_para,
        out_min_alloc,
        max_alloc,
        orig_ss,
        orig_sp,
        0,  # checksum
        orig_ip,
        orig_cs,
        0x1C,  # reloc table offset
        0,  # overlay number
    )

    for i, (r_off, r_seg) in enumerate(relocs):
        struct.pack_into("<HH", header, 0x1C + i * 4, r_off, r_seg)

    dst_path.parent.mkdir(parents=True, exist_ok=True)
    dst_path.write_bytes(bytes(header) + image)

    return {
        "input_size": len(raw),
        "output_size": total_size,
        "header_size": out_hdr_len,
        "image_size": len(image),
        "relocs": len(relocs),
        "cs": orig_cs,
        "ip": orig_ip,
        "ss": orig_ss,
        "sp": orig_sp,
        "min_alloc": out_min_alloc,
        "max_alloc": max_alloc,
    }


def main() -> int:
    if len(sys.argv) != 3:
        print(f"Usage: {sys.argv[0]} <input_lzexe.exe> <output_unpacked.exe>", file=sys.stderr)
        return 1

    info = unpack_lzexe(Path(sys.argv[1]), Path(sys.argv[2]))
    print(f"Unpacked {sys.argv[1]} -> {sys.argv[2]}")
    print(
        f"  Input size : {info['input_size']} B\n"
        f"  Output size: {info['output_size']} B (header {info['header_size']} B + image {info['image_size']} B)\n"
        f"  Relocations: {info['relocs']}\n"
        f"  CS:IP      : {info['cs']:04X}:{info['ip']:04X}\n"
        f"  SS:SP      : {info['ss']:04X}:{info['sp']:04X}\n"
        f"  min/max    : {info['min_alloc']:04X} / {info['max_alloc']:04X} paragraphs"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
