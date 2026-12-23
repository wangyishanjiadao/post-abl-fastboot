"""Run socrates Clock_InitBases, HWIO and DALSys against a mock GCD.

Requires a built socrates image, pefile and unicorn. No physical MMIO is touched.
"""

import struct
import unittest

import verify_rebuilt_images as verify

try:
    import pefile
    from unicorn import UC_ARCH_ARM64, UC_HOOK_CODE, UC_MODE_ARM, Uc
    from unicorn.arm64_const import UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_X0
except ImportError as exc:
    raise unittest.SkipTest("requires pefile and unicorn") from exc


DAL, HWIO, RAM, CLOCK = 0xC5000000, 0xC5100000, 0xC5200000, 0xC5300000
GET, ADD, SET, ALLOC = (RAM + off for off in (0x100, 0x104, 0x108, 0x10C))
STOP = RAM + 0x110
IMAGE = (verify.OUT / "target/product/sm8550/xiaomi-socrates/nosb_debug"
         / "images/uefi_socrates_nosb_v4.img")


@unittest.skipUnless(IMAGE.is_file(), "build sm8550/xiaomi-socrates first")
class SocratesHwio(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        outer, inner, _ = verify.extract_inner_fv(verify.parse_bootimg(IMAGE)["payload"][0x70:])
        cls.pei = next(s["data"] for f in outer["files"] if f["type"] == 3
                       for s in f["sections"] if s["type"] in (16, 18))
        cls.images = {}
        # The entry RVAs, table and service offsets below belong to these exact PEs.
        for base, name, digest in (
            (DAL, "DALSys", "8c7879e6a90f4d72f438822bcf42ea605ed6b5289aea35589e230de2aa15d2fb"),
            (HWIO, "HWIODxeDriver", "20811898258559f8ffd4606933249b840f192d99a23fb3e9a3a5353f1c42576c"),
            (CLOCK, "ClockDxe", "487a52911ec03336a333a4068f89eb712a8c22628d106a02d38eb7c9fbdb435d"),
        ):
            raw = next(s["data"] for f in inner["files"] if f["ui"] == name
                       for s in f["sections"] if s["type"] == 16)
            if verify.sha256_bytes(raw) != digest:
                raise AssertionError(f"Recheck {name} offsets before emulating")
            if base == DAL:
                cls.dal = raw
            pe = pefile.PE(data=raw)
            pe.relocate_image(base)
            cls.images[base] = pe.get_memory_mapped_image()

    def setUp(self):
        cpu = self.cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        cpu.mem_map(DAL, 0x210000)
        cpu.mem_map(CLOCK, 0x40000)
        for base, image in self.images.items():
            cpu.mem_write(base, image)
        self.spaces = [(lo, hi) for _, lo, hi in verify.socrates_prepi_regions(self.pei)]
        self.attributes = []
        self.errors = []
        self.pool = RAM + 0x8000
        # HWIO context, mapping cache and DAL function table.
        self.ptr(RAM + 0x88, DAL + 0x39218)
        self.ptr(RAM + 0x90, RAM + 0x2000)
        self.ptr(RAM + 0xC8, 1)
        self.ptr(HWIO + 0x6320, DAL + 0x240D0)
        self.ptr(DAL + 0x5CA50, RAM + 0x400)
        self.ptr(DAL + 0x5C9E8, RAM + 0x500)
        self.ptr(RAM + 0x438, GET)
        self.ptr(RAM + 0x418, ADD)
        self.ptr(RAM + 0x440, SET)
        self.ptr(RAM + 0x540, ALLOC)
        # Point the clock BSP at its seven stock base records and connect
        # its DAL HWIO handle to the real MapRegionByAddress method.
        self.ptr(CLOCK + 0x2EE40, CLOCK + 0x25B00)
        self.ptr(CLOCK + 0x2EEF0, RAM + 0x900)
        self.ptr(RAM + 0x908, RAM + 0xA00)
        self.ptr(RAM + 0xA58, HWIO + 0x1630)
        self.ptr(RAM + 0x910, RAM + 0xB00)
        self.ptr(RAM + 0xB10, RAM + 0xC00)
        self.ptr(RAM + 0xC10, RAM)
        for pc in (GET, ADD, SET, ALLOC, DAL + 0x1530, HWIO + 0x2A90):
            cpu.hook_add(UC_HOOK_CODE, self.service, begin=pc, end=pc)

    def ptr(self, addr, value):
        self.cpu.mem_write(addr, struct.pack("<Q", value))

    def service(self, cpu, pc, size, context):
        a, b, c, d = (cpu.reg_read(UC_ARM64_REG_X0 + i) for i in range(4))
        status = 0
        if pc == GET:
            mapped = any(lo <= a < hi for lo, hi in self.spaces)
            cpu.mem_write(b + 0x20, struct.pack("<I", 3 if mapped else 0))
        elif pc == ADD:
            self.assertEqual((a, d), (3, 1))  # MMIO, EFI_MEMORY_UC
            if any(b < hi and b + c > lo for lo, hi in self.spaces):
                status = (1 << 63) | 15  # EFI_ACCESS_DENIED, CoreConvertSpace
            else:
                self.spaces.append((b, b + c))
        elif pc == SET:
            self.assertIn((a, a + b), self.spaces)
            self.assertEqual(c, 1)
            self.attributes.append((a, b))
        elif pc == ALLOC:
            self.ptr(c, self.pool)
            self.pool += (b + 15) & ~15
        elif pc == DAL + 0x1530:
            self.errors.append((b - DAL, c, d))
        cpu.reg_write(UC_ARM64_REG_X0, status)
        cpu.reg_write(UC_ARM64_REG_PC, cpu.reg_read(UC_ARM64_REG_LR))

    def call(self, entry, *args):
        for i, value in enumerate(args):
            self.cpu.reg_write(UC_ARM64_REG_X0 + i, value)
        self.cpu.reg_write(UC_ARM64_REG_LR, STOP)
        self.cpu.reg_write(UC_ARM64_REG_SP, RAM + 0xF000)
        self.cpu.emu_start(entry, STOP, count=1000000)
        self.assertEqual(self.cpu.reg_read(UC_ARM64_REG_PC), STOP)
        self.assertEqual(self.cpu.reg_read(UC_ARM64_REG_SP), RAM + 0xF000)
        return self.cpu.reg_read(UC_ARM64_REG_X0)

    def lookup(self, key):
        self.cpu.mem_write(RAM + 0x600, key + b"\0")
        self.ptr(RAM + 0x700, 0)
        self.assertEqual(self.call(HWIO + 0x1650, RAM, RAM + 0x600, RAM + 0x700), 0)
        return struct.unpack("<Q", self.cpu.mem_read(RAM + 0x700, 8))[0]

    def test_clock_and_ufs_parent_windows(self):
        self.assertEqual(self.call(CLOCK + 0x1BE8), 0)
        bases = struct.unpack("<7Q", self.cpu.mem_read(CLOCK + 0x2F050, 56))
        self.assertEqual(bases, (0x17000000, 0x100000, 0x1FC0000, 0x3D00000,
                                 0xAA00000, 0xAE00000, 0xAC00000))
        self.assertIn((0x100000, 0x200000), self.attributes)
        count = len(self.attributes)
        self.assertEqual(self.lookup(b"+UFS_MEM_UFS"), 0x1D84000)
        self.assertEqual(self.lookup(b"+UFS_MEM_ICE"), 0x1D88000)
        self.assertEqual(self.attributes[count:], [(0x1D80000, 0x20000)])
        self.assertFalse(self.errors)

    def test_diag6_gcc_page_conflicts_with_whole_window(self):
        self.spaces.append((0x177000, 0x178000))
        self.assertEqual(self.call(CLOCK + 0x1BE8), 0xFFFFFFFF)
        self.assertEqual(self.errors, [(0x6BF8, 0x100000, 0x200000)])
        self.assertFalse(self.attributes)

    def test_partial_ufs_mapping_makes_dal_skip_rest(self):
        self.spaces.extend([(0x1D80000, 0x1D82000), (0x1D84000, 0x1D87000)])
        self.assertEqual(self.lookup(b"+UFS_MEM_UFS"), 0x1D84000)
        self.assertEqual(self.lookup(b"+UFS_MEM_ICE"), 0x1D88000)
        self.assertFalse(self.attributes)
        self.assertFalse(any(lo <= 0x1D88000 < hi for lo, hi in self.spaces))

    def test_verifier_rejects_partial_or_spanning_descriptors(self):
        cfg = verify.device_config.load_device_spec("sm8550/xiaomi-socrates")
        windows = cfg["verify"]["dynamic_hwio_windows"]
        verify.check_socrates_hwio(self.pei, self.dal, windows)
        offset = self.pei.index(b"IPC_ROUTER_TOP".ljust(32, b"\0")) + 32
        for addr, size, name in [(0x177000, 0x1000, "CLK_CTL"),
                                 (0xFF000, 0x202000, "CLK_CTL"),
                                 (0x1D80000, 0x2000, "UFS_MEM"),
                                 (0x1D84000, 0x3000, "UFS_MEM")]:
            with self.subTest(addr=addr):
                changed = bytearray(self.pei)
                struct.pack_into("<QQ", changed, offset, addr, size)
                with self.assertRaisesRegex(AssertionError, "overlaps dynamic HWIO " + name):
                    verify.check_socrates_hwio(changed, self.dal, windows)


if __name__ == "__main__":
    unittest.main(verbosity=2)
