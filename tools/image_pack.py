#!/usr/bin/env python3
"""Package a statically linked little-endian MicroBlaze ELF as a Nexys boot image."""
import argparse
from pathlib import Path
import struct
import zlib

from flash_layout import APP_LIMIT, APP_OFFSET, DDR_BASE, DDR_LIMIT

HEADER = struct.Struct("<4sHH10I")
ELF_HEADER = struct.Struct("<16sHH5I6H")
PROGRAM_HEADER = struct.Struct("<8I")
MAGIC = b"N7BI"
VERSION = 1
VECTOR_END = 0x28


def load_segments(raw):
    if len(raw) < ELF_HEADER.size:
        raise ValueError("truncated ELF")
    ident, kind, machine, version, entry, phoff, _, _, ehsize, entsize, count, *_ = ELF_HEADER.unpack_from(raw)
    if (ident[:7] != b'\x7fELF\x01\x01\x01' or kind != 2 or machine != 189 or version != 1
            or ehsize != ELF_HEADER.size or entsize != PROGRAM_HEADER.size or not count
            or phoff < ehsize or phoff + entsize * count > len(raw)):
        raise ValueError("expected static ELF32 little-endian MicroBlaze executable")
    segments = []
    for index in range(count):
        ptype, off, vma, lma, filesz, memsz, flags, align = PROGRAM_HEADER.unpack_from(raw, phoff + index * entsize)
        if ptype in (2, 3, 7):  # PT_DYNAMIC, PT_INTERP, PT_TLS
            raise ValueError("dynamic linking and TLS are unsupported")
        if ptype != 1:
            continue
        if (memsz < filesz or off + filesz > len(raw) or vma != lma
                or (align > 1 and ((align & (align - 1)) or (vma - off) % align))):
            raise ValueError("invalid PT_LOAD sizes, alignment or load address")
        if memsz:
            segments.append((vma, memsz, flags, raw[off:off + filesz]))
    segments.sort()
    if not segments:
        raise ValueError("empty ELF")
    for first, second in zip(segments, segments[1:]):
        if first[0] + first[1] > second[0]:
            raise ValueError("overlapping PT_LOAD ranges")
    return entry, segments


def pack(raw):
    entry, segments = load_segments(raw)
    base, _, flags, code = segments[0]
    if (base != DDR_BASE or flags != 5 or len(code) < VECTOR_END
            or any(s[2] not in (4, 6) for s in segments[1:])):
        raise ValueError("expected DDR vectors and a single leading RX segment")
    memsz = max(a + n for a, n, _, _ in segments) - base
    filesz = max(a + len(data) for a, _, _, data in segments if data) - base
    if not (filesz <= memsz <= DDR_LIMIT - base and filesz <= APP_LIMIT - APP_OFFSET - HEADER.size):
        raise ValueError("image exceeds DDR2 or flash partition")
    if entry & 3 or not (base <= entry <= base + len(code) - 4):
        raise ValueError("unaligned or non-executable entry")
    payload = bytearray(filesz)
    for addr, _, _, data in segments:
        if data:
            payload[addr - base:addr - base + len(data)] = data
    fields = (MAGIC, VERSION, HEADER.size, filesz, base, entry, len(code), memsz,
              zlib.crc32(payload), 0, 0, 0)
    prefix = HEADER.pack(*fields, 0)[:-4]
    return prefix + struct.pack("<I", zlib.crc32(prefix)) + payload


def check_bram(raw):
    entry, segments = load_segments(raw)
    if entry != 0 or segments[0][0] != 0 or any(a + n > 0x20000 for a, n, _, _ in segments):
        raise ValueError("loader reset vector or runtime footprint outside BRAM")
    if not any(a == 0 and (flags & 1) and len(data) >= 4 for a, _, flags, data in segments):
        raise ValueError("missing BRAM reset instruction")
    return max(a + n for a, n, _, _ in segments)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("output", type=Path, nargs="?")
    parser.add_argument("--check-bram", action="store_true")
    args = parser.parse_args()
    raw = args.elf.read_bytes()
    if args.check_bram:
        print(f"BRAM footprint {check_bram(raw)} / 131072 bytes")
    elif args.output:
        image = pack(raw)
        args.output.write_bytes(image)
        print(f"{len(image) - HEADER.size} payload bytes, CRC32 {zlib.crc32(image[HEADER.size:]):08x}")
    else:
        parser.error("specify the output image or --check-bram")


if __name__ == "__main__":
    main()
