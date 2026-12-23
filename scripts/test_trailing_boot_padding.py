"""Host tests for BootLib's input planner. Run under WSL with WORK_DIR set."""

import ctypes
import os
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
QCOM = ROOT / "src_overlay/Platforms/QcomModulePkg"
HEADER = (Path(os.getenv("WORK_DIR", ".")) / "mu_aloha_platforms/Platforms"
          / "QcomModulePkg/Include/Library/BootImage.h")

SHIM = """
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
typedef uint8_t UINT8, BOOLEAN;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef uint64_t UINT64, UINTN, EFI_STATUS;
typedef char CHAR8;
#define STATIC static
#define IN
#define OUT
#define OPTIONAL
#define CONST const
#define VOID void
#define TRUE 1
#define FALSE 0
#define EFI_SUCCESS 0
#define EFI_INVALID_PARAMETER 2
#define EFI_UNSUPPORTED 3
#define EFI_BAD_BUFFER_SIZE 4
#define EFI_COMPROMISED_DATA 33
#define EFI_ERROR(s) ((s) != 0)
#define MAX_UINT32 UINT32_MAX
#define MAX_UINT64 UINT64_MAX
#define MAX_UINTN UINTPTR_MAX
#define ZeroMem(p,n) memset(p,0,n)
#define AllocateZeroPool(n) calloc(1,n)
#define FreePool free
#define CompareMem memcmp
#define CopyMem memcpy
#define SwapBytes32 __builtin_bswap32
#define SwapBytes64 __builtin_bswap64
#define VA_LIST va_list
#define VA_START va_start
#define VA_END va_end
#define AsciiVSPrint vsnprintf
UINT32 PcdPablPaddedBootImageSize;
#define FixedPcdGet32(x) (x)
#include "BootImage.h"
"""


def between(text, start, end):
    left = text.index(start)
    return text[left:text.index(end, left)]


@unittest.skipUnless(HEADER.exists() and shutil.which("cc"), "requires WSL build tree and cc")
class BootPadding(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Compile the actual header parser, UEFI image guard, padding scanner
        # and planner. Leave all BlockIo access out of this test executable.
        hdr = (QCOM / "Include/Library/TrailingBoot.h").read_text(encoding="utf-8")
        c = (QCOM / "Library/BootLib/TrailingBoot.c").read_text(encoding="utf-8")
        code = SHIM + between(hdr, "#define PABL_BOOT_RESERVED_SIZE", "#pragma pack(1)")
        code += between(c, "#define TRAILING_BOOT_IO_CHUNK_SIZE", "STATIC UINT32\nCrc32StreamUpdate")
        code += between(c, "STATIC EFI_STATUS\nComputeAndroidBootPayloadEnd",
                        "STATIC EFI_STATUS\nLocateGptPartitionBlkIo")
        code += between(c, "EFI_STATUS\nValidateAndPlanTrailingBootImage",
                        "EFI_STATUS\nValidateAndTrimTrailingBootImage")
        with tempfile.TemporaryDirectory() as tmp:
            lib = Path(tmp) / "planner.so"
            subprocess.run(["cc", "-x", "c", "-", "-I", str(HEADER.parent),
                            "-shared", "-fPIC", "-O2", "-lz", "-o", str(lib)],
                           input=code, text=True, check=True)
            cls.lib = ctypes.CDLL(str(lib))
        cls.planner = cls.lib.ValidateAndPlanTrailingBootImage
        cls.planner.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_void_p,
                                ctypes.c_void_p, ctypes.c_uint64]
        cls.planner.restype = ctypes.c_uint64

    def setUp(self):
        self.logical = 96 * 1024
        self.image = bytearray(2 * self.logical)
        self.image[:8] = b"ANDROID!"
        struct.pack_into("<4I", self.image, 8, 4096, 0, 0, 1584)
        struct.pack_into("<I", self.image, 40, 4)
        self.image[8192:8196] = b"AVB0"  # GKI certificate area
        self.image[16384:16388] = b"AVB0"
        self.footer = struct.pack(">4sIIQQQ28x", b"AVBf", 1, 0, 12288, 16384, 896)
        self.image[self.logical-64:self.logical] = self.footer

    def plan(self, image, size=None, error=None):
        ctypes.c_uint32.in_dll(self.lib, "PcdPablPaddedBootImageSize").value = (
            self.logical if size is None else size)
        plan = ctypes.create_string_buffer(128)
        msg = ctypes.create_string_buffer(128)
        status = self.planner(bytes(image), len(image), plan, msg, len(msg))
        if error is not None:
            self.assertNotEqual(status, 0)
            self.assertIn(error, msg.value)
        else:
            self.assertEqual(status, 0, msg.value)
        return plan.raw

    def test_padded_and_mirrored_match_logical_plan(self):
        canonical = self.plan(self.image[:self.logical])
        self.assertEqual(struct.unpack_from("<QQII?7xQQQQ", canonical),
                         (8192, 12288 + 896 + 64, 4, 14, True, 12288, 16384, self.logical, 896))
        self.assertEqual(self.plan(self.image), canonical)
        self.image[-64:] = self.footer
        self.assertEqual(self.plan(self.image), canonical)

    def test_standard_full_size_footer_unchanged(self):
        self.image[self.logical-64:self.logical] = bytes(64)
        self.image[-64:] = self.footer
        self.assertEqual(self.plan(self.image), self.plan(self.image, size=0))
        self.assertEqual(struct.unpack_from("<Q", self.plan(self.image), 48)[0], len(self.image))

    def test_reject_unexpected_bytes(self):
        self.image[-64:] = self.footer
        for index, reason in [(12288, b"padding before"), (17280, b"padding after"),
                              (self.logical - 65, b"padding after"),
                              (self.logical, b"boot extension"), (-65, b"boot extension"),
                              (-1, b"Conflicting"), (-64, b"Conflicting")]:
            with self.subTest(index=index):
                bad = self.image.copy()
                bad[index] ^= 1
                self.plan(bad, error=reason)

    def test_no_opt_in_or_wrong_geometry(self):
        self.image[-64:] = self.footer
        self.plan(self.image, size=0, error=b"padding after")
        self.plan(self.image, size=self.logical // 2, error=b"padding after")
        struct.pack_into("<I", self.image, 40, 3)
        self.plan(self.image, error=b"padding after")

    def test_invalid_inner_bounds_and_magic(self):
        bad = self.image.copy()
        struct.pack_into(">Q", bad, self.logical - 64 + 20, self.logical - 64)
        self.plan(bad, error=b"Invalid AVB footer")
        self.image[16384] ^= 1
        self.plan(self.image, error=b"Invalid AVB footer")


if __name__ == "__main__":
    unittest.main(verbosity=2)
