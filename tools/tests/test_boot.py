"""Host regression tests for the shipped C loader, ELF packer and programming image."""
import ctypes as ct
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
import flash_layout as layout
import image_pack as packer

SRC = TOOLS.parent / "firmware/apps/fpga_bootloader/src"
U8 = ct.c_uint8
PTR = ct.POINTER(U8)
HeaderBytes = U8 * packer.HEADER.size


class Image(ct.Structure):
    _fields_ = [
        ("payload_bytes", ct.c_uint32),
        ("load_address", ct.c_uint32),
        ("entry_point", ct.c_uint32),
        ("executable_bytes", ct.c_uint32),
        ("memory_bytes", ct.c_uint32),
        ("payload_crc32", ct.c_uint32),
    ]


def sample_elf():
    base = layout.DDR_BASE
    code = bytes(range(256)) * 4
    initialized = b"initialized data"
    start = packer.ELF_HEADER.size + 2 * packer.PROGRAM_HEADER.size
    ident = b'\x7fELF\x01\x01\x01' + bytes(9)
    header = packer.ELF_HEADER.pack(ident, 2, 189, 1, base, packer.ELF_HEADER.size, 0, 0,
                                    packer.ELF_HEADER.size, packer.PROGRAM_HEADER.size, 2, 0, 0, 0)
    rx = packer.PROGRAM_HEADER.pack(1, start, base, base, len(code), len(code), 5, 4)
    data_addr = base + len(code) + 16
    rw = packer.PROGRAM_HEADER.pack(1, start + len(code), data_addr, data_addr,
                                    len(initialized), 128, 6, 4)
    return header + rx + rw + code + initialized


def replace_header(image, offset, value):
    data = bytearray(image)
    struct.pack_into("<I", data, offset, value)
    struct.pack_into("<I", data, 44, zlib.crc32(data[:44]))
    return bytes(data)


class Boot(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        tmp = Path(cls.temp.name)
        layout.write_header(tmp / "boot_layout.h")
        # Replace only the physical SPI read. All checks, copying and DDR readback
        # below execute the exact image.c linked into the BRAM loader.
        (tmp / "read.c").write_text("""
#include "image.h"
typedef enum boot_error (*reader)(uint32_t, uint8_t *, size_t);
reader io;
enum boot_error flash_read(uint32_t a, uint8_t *p, size_t n) { return io(a,p,n); }
""")
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC",
                        "-I", str(SRC), "-I", str(tmp), str(SRC / "image.c"), str(tmp / "read.c"),
                        "-o", str(tmp / "loader.so")], check=True)
        cls.lib = ct.CDLL(str(tmp / "loader.so"))
        cls.lib.image_decode.argtypes = [ct.POINTER(HeaderBytes), ct.POINTER(Image)]
        cls.lib.image_copy.argtypes = [ct.POINTER(Image), PTR]
        cls.lib.crc32_update.argtypes = [ct.c_uint32, PTR, ct.c_size_t]
        cls.lib.crc32_update.restype = ct.c_uint32
        cls.img = packer.pack(sample_elf())

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def decode(self, data):
        header = HeaderBytes.from_buffer_copy(data)
        image = Image()
        result = self.lib.image_decode(ct.byref(header), ct.byref(image))
        return result, image

    def test_decoded_image_fields(self):
        entry = layout.DDR_BASE + 0x50
        code, image = self.decode(replace_header(self.img, 16, entry))

        self.assertEqual(code, 0)
        self.assertEqual(image.payload_bytes, 1024 + 16 + len(b"initialized data"))
        self.assertEqual(image.load_address, layout.DDR_BASE)
        self.assertEqual(image.entry_point, entry)
        self.assertEqual(image.executable_bytes, 1024)
        self.assertEqual(image.memory_bytes, 1024 + 16 + 128)
        self.assertEqual(image.payload_crc32, zlib.crc32(self.img[packer.HEADER.size:]))

    def test_bounds_and_header_integrity(self):
        for offset, value, code in ((0, 0, 1), (4, 48 << 16 | 2, 2), (4, 1, 2), (8, 0, 3),
                                    (8, 0xffffffff, 3), (12, 0x50, 4), (12, 0xfffffff0, 4),
                                    (16, layout.DDR_BASE - 4, 5), (16, layout.DDR_BASE + 2, 5),
                                    (16, layout.DDR_BASE + 1024, 5), (20, 0x24, 3),
                                    (24, 0xffffffff, 4), (32, 1, 7), (36, 1, 7), (40, 1, 7)):
            with self.subTest(offset=offset, value=value):
                self.assertEqual(self.decode(replace_header(self.img, offset, value))[0], code)
        self.assertEqual(self.decode(bytes([255]) * 48)[0], 1)
        damaged = bytearray(self.img)
        damaged[28] ^= 1
        self.assertEqual(self.decode(damaged)[0], 6)

    def test_crc_polynomial(self):
        self.assertEqual(self.lib.crc32_update(0, (U8 * 9).from_buffer_copy(b"123456789"), 9), 0xcbf43926)

    def test_copy_and_recovery(self):
        for fault, expected in (("none", 0), ("crc", 8), ("partial_program", 8),
                                ("truncated", 10), ("spi", 11), ("ddr", 9)):
            with self.subTest(fault=fault):
                code, image = self.decode(self.img)
                self.assertEqual(code, 0)
                payload = bytearray(self.img[48:])
                dest = (U8 * (image.memory_bytes + 8))(*([0xaa] * (image.memory_bytes + 8)))
                if fault == "crc":
                    payload[-1] ^= 1
                if fault == "partial_program":
                    # NOR reads succeed after an interrupted program, even on an erased tail.
                    payload[512:] = b'\xff' * (len(payload) - 512)
                calls = []
                @ct.CFUNCTYPE(ct.c_int, ct.c_uint32, PTR, ct.c_size_t)
                def read(address, buf, size):
                    pos = address - layout.APP_OFFSET - 48
                    calls.append((pos, size))
                    if fault == "spi":
                        return 11
                    if fault == "truncated" and pos + size >= len(payload):
                        return 10
                    if fault == "ddr" and len(calls) == 5:
                        dest[0] ^= 1  # first chunk of second pass already reached DDR
                    ct.memmove(buf, bytes(payload[pos:pos + size]), size)
                    return 0
                ct.c_void_p.in_dll(self.lib, "io").value = ct.cast(read, ct.c_void_p).value
                self.assertEqual(self.lib.image_copy(ct.byref(image), dest), expected)
                self.assertTrue(all(0 < size <= 512 and 0 <= pos <= len(payload) - size for pos, size in calls))
                if expected == 0:
                    self.assertEqual(bytes(dest[:image.payload_bytes]), bytes(payload))
                    self.assertEqual(bytes(dest[image.payload_bytes:image.memory_bytes]),
                                     bytes(image.memory_bytes - image.payload_bytes))
                    self.assertEqual(bytes(dest[-8:]), b'\xaa' * 8)
                elif fault in ("crc", "partial_program", "truncated", "spi"):
                    self.assertEqual(bytes(dest), b'\xaa' * len(dest))

    def test_elf_segment_validation(self):
        elf = sample_elf()
        ph = packer.ELF_HEADER.size
        for offset, value in ((24, layout.DDR_BASE + 1024), (ph + 12, 0), (ph + 16, 0xffffffff),
                              (ph + 24, 7), (ph + 32 + 8, layout.DDR_BASE + 4),
                              (ph + 32, 2), (ph + 32 + 20, 0xffffffff)):
            with self.subTest(offset=offset):
                data = bytearray(elf)
                struct.pack_into("<I", data, offset, value)
                with self.assertRaises(ValueError):
                    packer.pack(data)
        for raw in (elf[:30], elf[:-1], b'\x7fELF' + bytes(128)):
            with self.assertRaises(ValueError):
                packer.pack(raw)

    def test_layout_and_mcs(self):
        layout.validate_layout(layout.CONFIG_BYTES, len(self.img))
        for config, img in ((layout.APP_OFFSET + 1, 1), (1, layout.APP_LIMIT - layout.APP_OFFSET + 1)):
            with self.assertRaises(ValueError):
                layout.validate_layout(config, img)

        def record(addr, kind, data=b""):
            raw = bytes([len(data)]) + struct.pack(">H", addr) + bytes([kind]) + data
            return ":" + (raw + bytes([-sum(raw) & 255])).hex()
        app = layout.APP_OFFSET >> 16
        sections = [record(0, 0, b"cfg"), record(0, 4, struct.pack(">H", app)),
                    record(0, 0, b"img"), record(0, 1)]
        path = Path(self.temp.name) / "test.mcs"
        for lines, good in ((sections, True), (sections[:-1], False), (sections[:2] + sections[3:], False),
                            ([sections[0]] + sections, False),
                            (sections[:2] + [record(0, 0, b"bad")] + sections[3:], False),
                            (sections[:-1] + [record(0, 4, b'\x00\xfc'), record(0, 0, b'X'), sections[-1]], False),
                            ([sections[0][:-2] + '00'] + sections[1:], False)):
            path.write_text("\n".join(lines) + "\n")
            if good:
                layout.verify_mcs(path, b"cfg", b"img")
            else:
                with self.assertRaises(ValueError):
                    layout.verify_mcs(path, b"cfg", b"img")


if __name__ == "__main__":
    unittest.main()
