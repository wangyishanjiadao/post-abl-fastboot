"""Run the built LinuxLoader, ChargerEx and PMIC FG code without a device.

Set LINUX_LOADER_MAP to the LinuxLoader.map from the same clean build.
"""

import os
import re
import struct
import unittest
import uuid
from pathlib import Path

import verify_rebuilt_images as verify

try:
    import pefile
    from unicorn import UC_ARCH_ARM64, UC_HOOK_CODE, UC_MODE_ARM, Uc
    from unicorn.arm64_const import UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_X0
except ImportError as exc:
    raise unittest.SkipTest("requires pefile and unicorn") from exc


LL, PM, EX, RAM = 0xC5000000, 0xC5100000, 0xC5200000, 0xC5300000
STOP, LOCATE, POWER, VOLT = RAM + 0x1000, RAM + 0x1004, RAM + 0x1008, RAM + 0x100C
FG = PM + 0x34BD0
IMAGE = (verify.OUT / "target/product/sm8550/xiaomi-socrates/nosb_debug"
         / "images/uefi_socrates_nosb_v4.img")
MAP = Path(os.getenv("LINUX_LOADER_MAP", "LinuxLoader.map"))


@unittest.skipUnless(IMAGE.is_file() and MAP.is_file(), "requires image and LINUX_LOADER_MAP")
class BatteryTelemetry(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.symbols = {s[3]: LL + int(s[0], 16) for line in MAP.read_text().splitlines()
                       if len(s := line.split()) == 4 and s[2] == "0"
                       and re.fullmatch("[0-9a-fA-F]{8}", s[0])}
        _, fv, _ = verify.extract_inner_fv(verify.parse_bootimg(IMAGE)["payload"][112:])
        cls.modules = {}
        for base, name, digest in (
            (LL, "LinuxLoader", None),
            (PM, "PmicDxe", "0cb2b82c1ba587f63ebb1336283c25b79cd08a07804a5d9cdfe313297f6e8ba4"),
            (EX, "ChargerExDxe", "77ce5b554736286940ee024001c31f080a144fbf45bcfabfedd1da9bee18c0bb"),
        ):
            raw = next(s["data"] for f in fv["files"] if f["ui"] == name
                       for s in f["sections"] if s["type"] == 16)
            if digest and verify.sha256_bytes(raw) != digest:
                raise AssertionError(f"Recheck {name} ABI before emulating")
            pe = pefile.PE(data=raw)
            pe.relocate_image(base)
            cls.modules[base] = pe.get_memory_mapped_image()

    def setUp(self):
        self.cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        for base, data in self.modules.items():
            self.cpu.mem_map(base, (len(data) + 4095) & ~4095)
            self.cpu.mem_write(base, data)
        self.cpu.mem_map(RAM, 0x20000)
        self.ptr(self.symbols["gBS"], RAM)
        self.ptr(RAM + 0x140, LOCATE)
        # ChargerEx without a backend returns EFI_UNSUPPORTED on both methods.
        self.cpu.mem_write(EX + 0x6198, b"\0")
        # Minimal single-cell PMIC config and QBG register descriptor.
        self.ptr(PM + 0x36578, RAM + 0x2000)
        self.ptr(PM + 0x389C8, RAM + 0x3000)
        self.ptr(RAM + 0x3000, RAM + 0x4000)
        self.ptr(RAM + 0x3008, PM + 0x35078)
        self.cpu.mem_write(PM + 0x35580, b"\0\1")
        self.uv = 4107123
        self.acc = 20800
        self.gauge = True
        self.current_error = 0
        self.reads = 0
        for pc in (LOCATE, POWER, VOLT, self.symbols["DebugPrint"], PM + 0x1937C,
                   PM + 0x193D8, PM + 0x21330, PM + 0x1CA98, PM + 0x14D9C,
                   PM + 0x1CAF4):
            self.cpu.hook_add(UC_HOOK_CODE, self.service, begin=pc, end=pc)

    def ptr(self, addr, value):
        self.cpu.mem_write(addr, struct.pack("<Q", value))

    def service(self, cpu, pc, size, context):
        x, y, _, reg, out, length = (cpu.reg_read(UC_ARM64_REG_X0 + i) for i in range(6))
        result = 0
        if pc == LOCATE:
            dest = cpu.reg_read(UC_ARM64_REG_X0 + 2)
            if x == self.symbols["gChargerExProtocolGuid"]:
                self.ptr(dest, EX + 0x60E8)
            else:
                self.assertEqual(cpu.mem_read(x, 16),
                                 uuid.UUID("9aed0312-724a-4209-8620-f93de0bbd8fb").bytes_le)
                self.ptr(dest, FG)
                if not self.gauge:
                    result = (1 << 63) | 14
        elif pc == POWER:
            cpu.mem_write(y, struct.pack("<III", 0, 3300, 3500))
        elif pc == VOLT:
            cpu.mem_write(x, struct.pack("<I", 4088))
        elif pc == PM + 0x1937C:
            cpu.mem_write(x, b"\0")
        elif pc == PM + 0x193D8:
            cpu.mem_write(x, bytes(4))
            result = self.current_error
        elif pc == PM + 0x21330:
            self.reads += 1
            self.assertEqual(cpu.mem_read(x, 6), b"VBATT\0")
            if self.uv is None:
                result = 1
            else:
                cpu.mem_write(y + 4, struct.pack("<I", self.uv))
        elif pc == PM + 0x1CA98:
            value = {0x4F43: 0x40, 0x4F47: 0, 0x4F80: self.acc}[reg]
            cpu.mem_write(out, value.to_bytes(length, "little"))
        elif pc == PM + 0x1CAF4:
            self.fail("unexpected SPMI write")
        cpu.reg_write(UC_ARM64_REG_X0, result)
        cpu.reg_write(UC_ARM64_REG_PC, cpu.reg_read(UC_ARM64_REG_LR))

    def call(self, name, *args):
        for i, arg in enumerate(args):
            self.cpu.reg_write(UC_ARM64_REG_X0 + i, arg)
        self.cpu.reg_write(UC_ARM64_REG_LR, STOP)
        self.cpu.reg_write(UC_ARM64_REG_SP, RAM + 0x1F000)
        self.cpu.emu_start(self.symbols[name], STOP, count=300000)
        self.assertEqual(self.cpu.reg_read(UC_ARM64_REG_PC), STOP)

    def text(self, address):
        return bytes(self.cpu.mem_read(address, 64)).split(b"\0", 1)[0].decode()

    def check(self, label, voltage, source, ocv):
        self.call("FormatFastbootBatteryInfo", RAM + 0x5000, RAM + 0x6000)
        self.assertIn(label, self.text(RAM + 0x5000))
        self.call("UpdateBatteryVariables")
        self.assertEqual(self.text(self.symbols["StrBatteryVoltage"]), voltage)
        self.assertEqual(self.text(self.symbols["StrBatterySource"]), source)
        self.assertEqual(self.text(self.symbols["StrBatteryOcv"]), ocv)

    def test_live_and_refresh(self):
        self.check("4107 mV", "4107", "pmic-fg", "4048")
        self.uv = 3876000
        self.check("3876 mV", "3876", "pmic-fg", "4048")

    def test_snapshot_only(self):
        self.uv = None
        self.check("4048 mV [PON OCV]", "0", "pon-ocv-only", "4048")

    def test_current_read_failure_preserves_independent_adc(self):
        self.current_error = 4
        self.check("4107 mV", "4107", "pmic-fg", "4048")

    def test_direct_charger_voltage_without_power_check(self):
        self.ptr(EX + 0x6100, VOLT)
        self.check("4088 mV", "4088", "charger-ex", "0")
        self.assertEqual(self.reads, 0)

    def test_reject_floor_and_out_of_range(self):
        self.acc = 0
        for self.uv in (0, 9900000, None):
            self.check("[FG=7]", "0", "unavailable", "0")

    def test_missing_or_wrong_protocol(self):
        self.gauge = False
        self.check("[FG=E]", "0", "unavailable", "0")
        self.gauge = True
        self.ptr(FG, 0x10018)
        self.check("[FG=3]", "0", "unavailable", "0")
        self.ptr(FG, 0x10019)
        self.ptr(FG + 0x18, 0)
        self.check("[FG=3]", "0", "unavailable", "0")
        self.assertEqual(self.reads, 0)

    def test_charger_low_voltage_keeps_priority(self):
        self.ptr(EX + 0x6110, POWER)
        self.check("3300 mV", "3300", "charger-ex", "0")
        self.assertEqual(self.text(self.symbols["StrBatterySocOk"]), "no")
        self.assertEqual(self.reads, 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
