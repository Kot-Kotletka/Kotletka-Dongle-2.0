"""The repairs of 1.4.27 on both actual linked images. Simulated nRF registers
and synthetic flash only: no device IO and no claim about silicon timing.
Build first: python build.py all [--deps-root ...]."""
import random
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
import check_settings as cs
from elf32 import Elf32
from native_elf import NativeArm
from test_cat_config import legacy_id
from test_cat_journal import record as journal_record
from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_LR, UC_ARM_REG_PC

JA, JB, A, B, ROLE, ID = 0x57000, 0x58000, 0x54000, 0x55000, 0x53000, 0x56000
KEYS = {0xd9000: b'K'*4096, 0xda000: b'Q'*4096}
NVMC = 0x4001e000
PROFILES = {'usb': 'USB', 'nano': 'NANO', 'holyiot': 'HOLYIOT21017'}
GPIOTE_CONFIG7 = 0x40006510 + 7*4


def legacy_role(options=0x8000013d | (750 << 16)):
    return struct.pack('<8I', *(x for w in (0x31465257, 0x100, options, 7) for x in (w, w ^ 0xffffffff)))


class Image(NativeArm):
    """Cold boot of a linked image with an NVMC that completes 1-ms erase parts."""

    def __init__(self, elf, pages):
        super().__init__(elf)
        self.uc.mem_map(0x10000000, 0x2000)
        self.uc.mem_map(0x40000000, 0x30000)
        self.uc.mem_map(0x50000000, 0x1000)
        self.uc.mem_write(0x10000010, cs.words(4096, 256))
        self.uc.mem_write(0x100000a4, cs.words(*cs.PHYSICAL))
        self.uc.mem_write(0x53000, b'\xff'*0x6000); self.uc.mem_write(0xd9000, b'\xff'*0x2000)
        for address, content in pages.items(): self.uc.mem_write(address, content)
        # Only idle NVMC, HFXO and power-failure comparator status are supplied.
        for register, value in ((NVMC+0x400, 1), (0x4000040c, 0x10001), (0x40000510, 0x39)):
            self.uc.mem_write(register, cs.words(value))
        self.erased, self.programmed, self.parts = [], [], {}
        self.uc.hook_add(UC_HOOK_MEM_WRITE, self.on_erase, begin=NVMC+0x518, end=NVMC+0x51b)
        for start, end in ((0x53000, 0x58fff), (0xd9000, 0xdafff)):
            self.uc.hook_add(UC_HOOK_MEM_WRITE, self.on_program, begin=start, end=end)
        self.call('cat_runtime_boot', instruction_limit=30000000)

    def on_erase(self, uc, access, address, size, value, user):
        assert int.from_bytes(uc.mem_read(NVMC+0x504, 4), 'little') == 2
        self.parts[value] = self.parts.get(value, 0) + 1
        if self.parts[value] == 85:
            uc.mem_write(value, b'\xff'*4096); self.erased.append(value)

    def on_program(self, uc, access, address, size, value, user):
        self.programmed.append(address)

    def page(self, address, size=4096): return bytes(self.uc.mem_read(address, size))
    def radio(self): return self.call('cat_runtime_radio_allowed')

    def boundary(self, name, result=0):
        def leave(uc, address, size, user):
            uc.reg_write(UC_ARM_REG_R0, result); uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
        start = self.address(name) & ~1
        self.uc.hook_add(UC_HOOK_CODE, leave, begin=start, end=start)

    def get(self, command):
        # The RNG is a boundary: the page is then sent without a session cookie.
        self.boundary('nrf_drv_rng_rand', 1)
        assert self.call('cat_control_get', command, cs.PTR, cs.PTR+8)
        return bytes(self.uc.mem_read(int.from_bytes(self.uc.mem_read(cs.PTR, 4), 'little'), 64))


def both(test):
    def run(self):
        for profile, elf in self.elves.items():
            with self.subTest(profile=profile): test(self, elf)
    return run


class Images(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.elves = {p: Elf32(ROOT/'build'/p/('CAT_1.4.27_%s.elf' % s)) for p, s in PROFILES.items()}

    def assert_kept(self, machine, pages):
        for address, content in pages.items():
            self.assertEqual(machine.page(address, len(content)), content, hex(address))

    @both
    def test_used_board_with_a_former_application_in_the_journal_pages_starts(self, elf):
        noise = bytes(random.Random(5).getrandbits(8) for _ in range(4096))
        saved = cs.record(8, 1, 4, cs.OPTIONS, 3, (0x11223344, 0xaabbccdd))
        for journal in ({JA: noise}, {JB: b'\0'*16}, {JA: noise, JB: noise}):
            machine = Image(elf, {A: saved, **KEYS, **journal})
            self.assertEqual((machine.radio(), machine.call('cat_storage_status')), (1, 0))
            self.assertEqual(machine.erased, list(journal))
            self.assertEqual(machine.programmed, [])
            self.assertEqual(machine.page(JA, 8192), b'\xff'*8192)
            self.assert_kept(machine, {A: saved, **KEYS})
            self.assertEqual(cs.cfg(machine)[22:24], (0x11223344, 0xaabbccdd))

    @both
    def test_first_journal_record_cut_at_every_word_starts(self, elf):
        for words in range(1, 8):
            for target, operation in ((A, 1), (B, 1), (0xd9000, 1), (0xda000, 1), (0xd9000, 2)):
                first = journal_record(1, target, operation)[:4*words]
                machine = Image(elf, {JA: first, ROLE: legacy_role(), ID: legacy_id(), **KEYS})
                self.assertEqual((machine.radio(), machine.call('cat_storage_status')), (1, 0))
                self.assertEqual(machine.erased, [JA])
                self.assert_kept(machine, {ROLE: legacy_role(), ID: legacy_id(), **KEYS})
                self.assertEqual(cs.cfg(machine)[22:24], (11, 22))

    @both
    def test_committed_first_record_still_recovers_its_own_target(self, elf):
        machine = Image(elf, {JA: journal_record(1, A), A: b'\0'*4096, ROLE: legacy_role(), ID: legacy_id(), **KEYS})
        self.assertEqual((machine.radio(), machine.erased), (1, [A]))
        self.assertEqual(cs.cfg(machine)[22:24], (11, 22))
        self.assert_kept(machine, KEYS)

    @both
    def test_first_settings_record_cut_at_every_word_keeps_legacy_settings(self, elf):
        new = cs.record(8, 0, 4, cs.OPTIONS, 3, (55, 66))
        journal = journal_record(1, A)+journal_record(2)
        for words in range(17):
            machine = Image(elf, {JA: journal, A: new[:4*words], ROLE: legacy_role(), ID: legacy_id(), **KEYS})
            state = cs.cfg(machine)
            self.assertEqual((machine.radio(), machine.erased, machine.programmed, state[18]), (1, [], [], 0))
            self.assertEqual(state[22:24], (55, 66) if words == 16 else (11, 22))
            self.assertEqual((state[2] >> 8) & 255, 0 if words == 16 else 1, 'amplifier board setting')
            self.assert_kept(machine, {ROLE: legacy_role(), ID: legacy_id(), **KEYS})

    @both
    def test_damaged_journal_keeps_radio_off_keeps_management_and_names_the_cause(self, elf):
        damaged = bytearray(journal_record(1, 0xd9000)); damaged[13] ^= 1
        machine = Image(elf, {JA: bytes(damaged), **KEYS})
        self.assertEqual((machine.radio(), machine.erased, machine.programmed), (0, [], []))
        self.assert_kept(machine, {JA: bytes(damaged), **KEYS})
        page = machine.get(0xc2)
        self.assertEqual(page[14], 0x80)
        self.assertEqual(int.from_bytes(page[15:19], 'little'), 0x00100101)
        self.assertEqual(cs.command(machine, 0xc2, b'\5DFU!'), 1)

    @both
    def test_version_page(self, elf):
        machine = Image(elf, {})
        self.assertEqual((machine.radio(), machine.erased, machine.programmed), (1, [], []))
        self.assertEqual(tuple(machine.get(0xa9)[15:19]), (1, 4, 27, 3))
        self.assertEqual(int.from_bytes(machine.get(0xc2)[7:11], 'little'), 0x00010310)
        self.assertEqual(int.from_bytes(machine.get(0xc2)[15:19], 'little'), 0)

    @both
    def test_amplifier_follows_the_profile_or_is_fixed_on_holyiot(self, elf):
        fixed = elf is self.elves['holyiot']
        for board in (0, 1):
            for pages in ({A: cs.record(8, board)}, {ROLE: legacy_role(), ID: legacy_id()} if board else {}):
                machine = Image(elf, pages)
                self.assertEqual(machine.radio(), 1)
                self.assertEqual(machine.get(0xc2)[12], 1 if fixed else board, pages.keys())
                self.assertEqual(machine.call('cat_fem_prepare_rx'), 1)
                driven = int.from_bytes(machine.uc.mem_read(GPIOTE_CONFIG7, 4), 'little')
                self.assertEqual(driven, 0x1803 if fixed or board else 0, 'TXEN on GPIOTE7, RXEN on P0.22')
        machine = Image(elf, {A: cs.record(8, 0)})
        self.assertEqual(cs.command(machine, 0xc2, b'\0\0\0'), 0 if fixed else 1, 'BARE profile')
        machine = Image(elf, {A: cs.record(8, 0)})
        self.assertEqual(cs.command(machine, 0xc2, b'\0\0\1'), 1, 'RFX2401C profile')

    @both
    def test_no_feature_length_byte_reads_past_the_64_byte_report(self, elf):
        report, seen = 0x20036800, 0
        machine = Image(elf, {})
        machine.boundary('nrf_log_frontend_std_0'); machine.boundary('nrf_log_frontend_std_1') # Text log only.
        machine.boundary('bootloader_enter'); machine.boundary('nrf_drv_rng_rand', 1)
        clean = {a: machine.page(a, n) for a, n in ((0x20000000, 0x40000), (0x53000, 0x6000), (0xd9000, 0x2000))}
        outside = []
        machine.uc.hook_add(UC_HOOK_MEM_READ, lambda uc, access, address, size, value, user:
                            outside.append(hex(address)) if address+size > report+64 else None,
                            begin=report, end=report+263)
        for command in (0x82, 0x83, 0x89, 0x8c, 0x9a, 0x9b, 0xa2, 0xa4, 0xa9, 0xaa, 0xad, 0xb0, 0xb1, 0xb5, 0xc2, 0xc5):
            for length in (*range(0, 8), 24, 32, *range(58, 70), 127, 128, 253, 254, 255):
                for address, content in clean.items(): machine.uc.mem_write(address, content)
                body = b'CLI'+b'a'*58 if command == 0x9b else bytes(range(1, 62))
                machine.uc.mem_write(report, (bytes([0xff, command, length])+body)[:64]+b'#'*200)
                machine.call('wm_stock_hid_report_parser', 0xff, 0, report)
                self.assertEqual(outside, [], (hex(command), length))
                if command != 0x9b: continue
                ring = machine.page(machine.address('stock_cli_input_buf'), 64)
                typed = length-3 if 3 <= length <= 61 else 0
                self.assertEqual((ring.count(b'a'), ring.count(b'#')), (typed, 0), length)
                seen += typed
        self.assertGreater(seen, 100, 'The console path itself must work')


if __name__ == '__main__': unittest.main(verbosity=2)
