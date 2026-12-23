"""Execute socrates UFSDxe warm-start paths in Unicorn, without a phone.

Optional host test: python scripts/test_socrates_ufs.py (pefile, unicorn).
Only the UIC register model and services named below are simulated.
"""

import json
import struct
import unittest
import uuid
from pathlib import Path

try:
    import pefile
    from unicorn import UC_ARCH_ARM64, UC_HOOK_CODE, UC_MODE_ARM, Uc
    from unicorn.arm64_const import (
        UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_SP,
        UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2,
        UC_ARM64_REG_X19, UC_ARM64_REG_X20,
    )
except ImportError as exc:
    raise unittest.SkipTest("requires pefile and unicorn") from exc


ROOT = Path(__file__).resolve().parents[1]
DRIVER = (ROOT / "src_overlay/Platforms/KailuaPkg"
          / "Device/xiaomi-socrates/Binaries/QcomPkg/Drivers/UFSDxe/UFSDxe.efi")
BASE = 0xC5100000
HOST = BASE + 0x1E540
BS = 0xC5200000
CLOCK = BS + 0x1000
DMA = BS + 0x2000
STACK = BS + 0xF000
STOP = BS + 0xF100


class UfsWarmStart(unittest.TestCase):
    def setUp(self):
        cpu = self.cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        pe = pefile.PE(str(DRIVER))
        pe.relocate_image(BASE)
        cpu.mem_map(BASE, pe.OPTIONAL_HEADER.SizeOfImage)
        cpu.mem_write(BASE, pe.get_memory_mapped_image())
        cpu.mem_map(BS, 0x10000)
        cpu.mem_map(0x177000, 0x1000)
        cpu.mmio_map(0x1D84000, 0x3000, self.read_hc, None, self.write_hc, None)
        self.hc = {0x20: 0, 0x30: 9, 0xE4: 0x50000000}  # device present, UIC ready
        self.allocation = DMA
        self.commands = []
        self.fail_command = None
        self.steps = []
        self.router = True
        self.pointer(BS + 0x600, BS + 0x608)
        # The stock log sink looks up the HOB list in the EFI system table.
        self.pointer(BASE + 0x1E070, BS + 0xA00)
        self.pointer(BS + 0xA68, 1)
        self.pointer(BS + 0xA70, BS + 0xB00)
        hob_guid = uuid.UUID("7739f24c-93d7-11d4-9a3a-0090273fc14d")
        cpu.mem_write(BS + 0xB00, hob_guid.bytes_le + struct.pack("<Q", BS + 0xC00))
        cpu.mem_write(BS + 0xC00, struct.pack("<HHI", 0xFFFF, 8, 0))
        self.pointer(BASE + 0x1E078, BS)
        self.pointer(BS + 0x140, BS + 0x400)
        self.pointer(BS + 0xF8, BS + 0x404)
        for i in (8, 16, 32, 48):
            self.pointer(CLOCK + i, BS + 0x500 + i)
        # PMIC votes, DMA allocation and stock log sink have no hardware here.
        for pc in (BASE + 0x174F8, BASE + 0x170F4, BASE + 0x174DC,
                   BS + 0x400, BS + 0x404, BS + 0x508, BS + 0x510,
                   BS + 0x520, BS + 0x530, BS + 0x608):
            cpu.hook_add(UC_HOOK_CODE, self.service, begin=pc, end=pc)

    def pointer(self, addr, val):
        self.cpu.mem_write(addr, struct.pack("<Q", val))

    def service(self, cpu, pc, size, context):
        result = 0
        out = cpu.reg_read(UC_ARM64_REG_X2)
        if pc == BASE + 0x170F4:
            result = self.allocation
        elif pc == BS + 0x400:
            guid = cpu.reg_read(UC_ARM64_REG_X0)
            if guid == BASE + 0x1C1E8:
                self.pointer(out, CLOCK)
            elif guid == BASE + 0x1C1F8:  # HWIO
                self.pointer(out, BS + 0x800)
            elif guid in (BASE + 0x1C2D8, BASE + 0x1C278):
                result = (1 << 63) | 14  # use the platform fallback values
            else:
                self.assertEqual(cpu.mem_read(guid, 16),
                                 uuid.UUID("d2b2b828-0826-48a7-b3df-983c006024f0").bytes_le)
                if self.router:
                    self.pointer(out, BS + 0x600)
                else:
                    result = (1 << 63) | 14  # EFI_NOT_FOUND
        elif pc == BS + 0x608:
            self.assertEqual(cpu.reg_read(UC_ARM64_REG_X0), 1)
            self.assertEqual(out, 1)
            self.steps.append(cpu.reg_read(UC_ARM64_REG_X1) - 0x03058550)
            # A diagnostic error and clobbered scratch registers must not
            # affect the original call, arguments, stack or return address.
            result = (1 << 63) | 7
            for i in range(1, 18):
                cpu.reg_write(UC_ARM64_REG_X0 + i, 0xBAD)
        elif pc == BS + 0x508:
            self.pointer(out, 1)
        elif pc == BS + 0x520:
            cpu.mem_write(out, b"\x01")
        cpu.reg_write(UC_ARM64_REG_X0, result)
        cpu.reg_write(UC_ARM64_REG_PC, cpu.reg_read(UC_ARM64_REG_LR))

    def read_hc(self, cpu, offset, size, context):
        self.assertEqual(size, 4)
        return self.hc.get(offset, 0)

    def write_hc(self, cpu, offset, size, value, context):
        self.assertEqual(size, 4)
        self.assertNotEqual(offset, 0x34, "unexpected controller reset")
        if offset == 0x20:  # interrupt status, write one to clear
            self.hc[offset] = self.hc.get(offset, 0) & ~value
            return
        self.hc[offset] = value
        if offset == 0x90:
            self.commands.append(value)
            self.hc[0x20] |= 0x400  # command completed
            if value == self.fail_command:
                self.hc[0x98] = 1
                self.hc[0x20] |= 4  # stale UIC error on an already awake link
            elif value == 0x18:
                self.hc[0x20] |= 0x20  # Hibern8 exit
            elif value == 3:
                self.assertFalse(self.hc[0x20] & 4, "stale error reached PEER_GET")
                self.hc[0x9C] = 4

    def run_to(self, start, stop=STOP):
        cpu = self.cpu
        cpu.reg_write(UC_ARM64_REG_SP, STACK)
        cpu.reg_write(UC_ARM64_REG_LR, STOP)
        cpu.emu_start(BASE + start, stop, count=100000)
        self.assertEqual(cpu.reg_read(UC_ARM64_REG_PC), stop)
        return cpu.reg_read(UC_ARM64_REG_X0)

    def init(self):
        self.cpu.mem_write(HOST + 0x49, b"\1\1")  # warm boot, publish queues
        self.cpu.reg_write(UC_ARM64_REG_X0, HOST)
        result = self.run_to(0xFCC4)
        self.assertEqual(self.cpu.reg_read(UC_ARM64_REG_SP), STACK)
        self.assertEqual(self.hc[0x50], DMA)
        self.assertEqual(self.hc[0x70], DMA + 0x1000)
        self.assertEqual(self.cpu.mem_read(0x177074, 4), struct.pack("<I", 0x4000))
        return result

    def test_hibernating(self):
        self.assertEqual(self.init(), 0)
        self.assertEqual(self.steps, [3, 4, 5, 6])
        self.assertEqual(self.commands, [0x18, 3, 1, 1, 2])
        self.assertEqual(self.hc[0x60], 1)

    def test_ufs_entry_to_device_info(self):
        # Feed the driver's own boot device check a synthetic IMEM cookie.
        # Stop at GetDeviceInfo. No device data or storage I/O is required.
        imem = 0x146AA000
        self.cpu.mem_map(imem, 0x1000)
        self.cpu.mem_write(imem, struct.pack("<II", 0xC1F8DB40, 3))
        self.cpu.mem_write(imem + 0x50, struct.pack("<I", 8))
        self.cpu.mem_map(0x1FC8000, 0x1000)
        self.pointer(BS + 0x808, BS + 0x900)
        # HWIO returns the subregion address, not the parent window base.
        subregions = {b"+UFS_MEM_UFS": 0x1D84000, b"+UFS_MEM_ICE": 0x1D88000}
        requests = []
        starts = []

        def platform(cpu, pc, size, context):
            result = 0
            x0 = cpu.reg_read(UC_ARM64_REG_X0)
            x1 = cpu.reg_read(UC_ARM64_REG_X1)
            if pc == BASE + 0x5D04:
                if x0 == BASE + 0x1889C:
                    cpu.mem_write(x1, struct.pack("<I", imem))
                else:
                    result = (1 << 63) | 14
            elif pc == BS + 0x900:
                key = bytes(cpu.mem_read(x1, 32)).split(b"\0", 1)[0]
                requests.append(key)
                self.pointer(cpu.reg_read(UC_ARM64_REG_X2), subregions[key])
            elif pc == BASE + 0xD2EC:
                starts.append(bytes(cpu.mem_read(x1, 6)))
            cpu.reg_write(UC_ARM64_REG_X0, result)
            cpu.reg_write(UC_ARM64_REG_PC, cpu.reg_read(UC_ARM64_REG_LR))

        # Platform configuration, HWIO maps, NOP, SCSI transport and
        # descriptor reads after the device is started.
        for pc in (BS + 0x900, BASE + 0x5D04, BASE + 0xDEE4, BASE + 0xD2EC,
                   BASE + 0xBBAC, BASE + 0xAB20, BASE + 0xAC3C, BASE + 0xB5F0,
                   BASE + 0xC21C, BASE + 0xC350, BASE + 0xBD98):
            self.cpu.hook_add(UC_HOOK_CODE, platform, begin=pc, end=pc)
        self.run_to(0x388C, BASE + 0x96A8)
        self.assertEqual(requests, list(subregions))
        self.assertEqual(self.steps, list(range(1, 9)))
        self.assertEqual(starts, [bytes.fromhex("1b0000001000")] * 2)

    def test_already_awake(self):
        self.fail_command = 0x18
        self.assertEqual(self.init(), 0)
        self.assertEqual(self.commands, [0x18, 3, 1, 1, 2])
        self.assertEqual(self.hc[0x60], 1)

    def test_peer_get_failure_still_fails_init(self):
        self.fail_command = 3
        self.assertNotEqual(self.init(), 0)
        self.assertEqual(self.commands, [0x18, 3])
        self.assertNotIn(0x60, self.hc)

    def test_cold_path_does_not_use_warm_hook(self):
        self.cpu.reg_write(UC_ARM64_REG_X0, HOST)
        self.run_to(0xFCC4, BASE + 0x16FB4)
        self.assertEqual(self.steps, [3])
        self.assertFalse(self.commands)

    def test_allocation_failure_stops_before_clock_and_uic(self):
        self.allocation = 0
        self.cpu.mem_write(HOST + 0x49, b"\1\1")
        self.cpu.reg_write(UC_ARM64_REG_X0, HOST)
        self.assertNotEqual(self.run_to(0xFCC4), 0)
        self.assertEqual(self.steps, [3])
        self.assertFalse(self.commands)
        self.assertNotIn(0x50, self.hc)

    def test_initialized_host_skips_exit(self):
        self.cpu.mem_write(HOST + 1, b"\1")
        self.cpu.mem_write(HOST + 0x49, b"\1\1")
        self.pointer(HOST + 8, 0x1D80000)
        self.pointer(HOST + 0x10, DMA)
        self.pointer(HOST + 0x18, DMA + 0x1000)
        self.cpu.reg_write(UC_ARM64_REG_X0, HOST)
        self.assertEqual(self.run_to(0xFCC4), 0)
        self.assertEqual(self.steps, [4])
        self.assertEqual(self.commands, [3, 1, 1, 2])

    def test_patch_sites_are_executable_and_relocation_free(self):
        cfg = json.loads((ROOT / "config/devices/sm8550/xiaomi-socrates.json")
                         .read_text(encoding="utf-8"))
        pe = pefile.PE(str(DRIVER))
        claimed = set()
        for offset, hex_data in cfg["verify"]["dxe_binary_patches"]["UFSDxe"]:
            addr = int(offset, 16)
            data = bytes.fromhex(hex_data)
            sites = set(range(addr, addr + len(data)))
            self.assertTrue(claimed.isdisjoint(sites))
            claimed.update(sites)
            self.assertEqual(pe.get_offset_from_rva(addr), addr)
            self.assertTrue(pe.get_section_by_rva(addr).IMAGE_SCN_MEM_EXECUTE)
            self.assertEqual(pe.get_data(addr, len(data)), data)
        for block in pe.DIRECTORY_ENTRY_BASERELOC:
            for item in block.entries:
                if item.type:
                    self.assertTrue(claimed.isdisjoint(range(item.rva, item.rva + 8)))

    def test_no_second_domain_setup(self):
        self.cpu.reg_write(UC_ARM64_REG_X0, 0xBAD)
        self.assertEqual(self.run_to(0x3A00, BASE + 0x94EC), 0)
        self.assertEqual(self.cpu.reg_read(UC_ARM64_REG_X1), 0xD0)
        self.assertEqual(self.steps, [2])

    def test_no_status_protocol(self):
        self.router = False
        self.assertEqual(self.init(), 0)
        self.assertEqual(self.steps, [])
        self.assertEqual(self.commands, [0x18, 3, 1, 1, 2])

    def test_entry_and_device_info_arguments(self):
        for site, callee in [(0x38F0, 0x71D0), (0x3A50, 0x96A8)]:
            self.cpu.reg_write(UC_ARM64_REG_X0, DMA)
            self.cpu.reg_write(UC_ARM64_REG_X1, STACK - 0x100)
            self.assertEqual(self.run_to(site, BASE + callee), DMA)
            self.assertEqual(self.cpu.reg_read(UC_ARM64_REG_X1), STACK - 0x100)
            self.assertEqual(self.cpu.reg_read(UC_ARM64_REG_LR), BASE + site + 4)
            self.assertEqual(self.cpu.reg_read(UC_ARM64_REG_SP), STACK)
        self.assertEqual(self.steps, [1, 8])

    def test_device_lun_start_preserves_error_branch(self):
        self.cpu.reg_write(UC_ARM64_REG_X19, DMA)
        self.cpu.reg_write(UC_ARM64_REG_X20, 0xD0)
        self.assertEqual(self.run_to(0x9568, BASE + 0xAA0C), DMA)
        self.assertEqual(self.cpu.reg_read(UC_ARM64_REG_X1), 1)
        self.assertEqual(self.cpu.reg_read(UC_ARM64_REG_LR), BASE + 0x9578)
        self.assertEqual(self.steps, [7])
        self.cpu.reg_write(UC_ARM64_REG_X0, 1)
        self.run_to(0x9578, BASE + 0x9528)

    def test_other_lun_unmodified(self):
        self.cpu.reg_write(UC_ARM64_REG_X20, 1)
        self.run_to(0x9568, BASE + 0x95E4)


if __name__ == "__main__":
    unittest.main(verbosity=2)
