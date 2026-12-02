"""Run the source-built WCF2 reader on legacy-format flash fixtures. No device IO."""
from pathlib import Path
import json
import random
import struct
import unittest
import zlib
from unicorn import UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_PRIMASK

import probe
from native_elf import NativeArm

A, B, ROLE, ID = 0x54000, 0x55000, 0x53000, 0x56000
PHYSICAL = (0x996b066e, 0x00001ead)  # Synthetic fixture, not a hardware read.


def record(seq=1, *, board=0, power=8, role=0, options=0x13d, flags=0, low=0, high=0):
    words = [0x32464357, seq, role | (board << 8) | ((power & 255) << 16), options,
             0, 0, 0, 0, 0, 0, low, high, flags, 0]
    crc = zlib.crc32(struct.pack('<14I', *words))
    return struct.pack('<16I', *words, crc, crc ^ 0xffffffff)


def legacy_id(low=11, high=22):
    return struct.pack('<8I', 0x36474657, 0x36474657 ^ 0xffffffff,
                       low, high, low ^ 0xffffffff, high ^ 0xffffffff, 0x9f, 0xffffff60)


class CatConfig(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.elf = probe.link('cat_config', 'cat_config_probe.ld', (
            'firmware/cat_config.c',))

    def instance(self, pages=None):
        machine = NativeArm(self.elf)
        machine.uc.mem_map(ROLE, 0x4000)
        machine.uc.mem_write(ROLE, b'\xff'*0x4000)
        machine.uc.mem_map(0x10000000, 0x1000)
        machine.uc.mem_write(0x100000a4, struct.pack('<II', *PHYSICAL))
        for address, data in (pages or {}).items():
            machine.uc.mem_write(address, data)
        writes = []
        machine.uc.hook_add(UC_HOOK_MEM_WRITE,
                            lambda uc, access, address, size, value, user: writes.append(address),
                            begin=ROLE, end=ID+4095)
        machine.flash_writes = writes
        return machine

    def load(self, pages=None):
        machine = self.instance(pages)
        before = bytes(machine.uc.mem_read(ROLE, 0x4000))
        machine.call('cat_config_load')
        self.assertEqual(machine.flash_writes, [])
        self.assertEqual(bytes(machine.uc.mem_read(ROLE, 0x4000)), before)
        words = struct.unpack('<24I', machine.uc.mem_read(machine.call('cat_config_current'), 96))
        return machine, dict(record=words[:16], active=words[16], persistent=words[17],
                            error=words[18], legacy=words[19], physical=words[20:22], effective=words[22:24])

    def test_existing_cat_record_is_loaded_byte_for_byte_without_flash_write(self):
        options = 0x13d | 0x80000000 | (750 << 16) | (12 << 27)
        saved = record(123, board=1, power=-4, options=options, flags=3, low=55, high=66)
        _, state = self.load({A: saved})
        self.assertEqual(struct.pack('<16I', *state['record']), saved)
        self.assertEqual((state['active'], state['persistent'], state['error']), (A, 1, 0))
        self.assertEqual(state['effective'], (55, 66))

    def test_vectors_generated_by_original_v1322_fixtures(self):
        fixture = json.loads((Path(__file__).with_name('fixtures')/'wcf2_legacy_vectors.json').read_text(encoding='utf-8'))
        for vector in fixture['vectors']:
            with self.subTest(vector=vector['name']):
                saved = bytes.fromhex(vector['hex'])
                address = {'WCF2': A, 'WRF1': ROLE, 'WFG6': ID}[vector['format']]
                _, state = self.load({address: saved})
                self.assertEqual(state['error'], 0)
                if vector['format'] == 'WCF2':
                    self.assertEqual(struct.pack('<16I', *state['record']), saved)
                    self.assertEqual(state['active'], A)
                elif vector['format'] == 'WRF1':
                    self.assertEqual(state['record'][1:4], (19, 0x00080100, 0x82ee013d))
                else:
                    self.assertEqual(state['effective'], (0x9abcdef0, 0x12345678))
                    self.assertEqual(state['legacy'], 1)

    def test_latest_copy_and_sequence_wrap_match_existing_ordering(self):
        for first, second, expected in ((1, 2, B), (2, 1, A), (5, 5, A),
                                         (0xffffffff, 0, B), (0, 0xffffffff, A)):
            with self.subTest(first=first, second=second):
                _, state = self.load({A: record(first), B: record(second)})
                self.assertEqual(state['active'], expected)

    def test_any_single_byte_corruption_or_missing_commit_uses_other_copy(self):
        valid = record(2)
        for byte in range(64):
            damaged = bytearray(valid)
            damaged[byte] ^= 1
            _, state = self.load({A: record(1), B: bytes(damaged)})
            self.assertEqual(state['active'], A, byte)
        for programmed_words in range(16):
            _, state = self.load({A: record(1), B: valid[:4*programmed_words]})
            self.assertEqual(state['active'], A, programmed_words)

    def test_corrupt_ab_does_not_resurrect_stale_legacy_id(self):
        options = 0x8000013d
        legacy_role = struct.pack('<8I', 0x31465257, 0xceb9ada8, 0, 0xffffffff,
                                  options, options ^ 0xffffffff, 7, 0xfffffff8)
        _, state = self.load({A: bytes(64), B: bytes(64), ID: legacy_id(), ROLE: legacy_role})
        self.assertEqual(state['error'], 1)
        self.assertEqual(state['effective'], PHYSICAL)
        self.assertEqual(state['record'][3], 0x13d)
        self.assertEqual(state['record'][12], 1)
        self.assertEqual(state['active'], 0)

    def test_blank_pages_allow_read_only_legacy_migration(self):
        options = 0x13d | 0x80000000 | (750 << 16)
        legacy_role = struct.pack('<8I', 0x31465257, 0xceb9ada8,
                                  0x100, 0xfffffeff, options, options ^ 0xffffffff, 7, 0xfffffff8)
        _, state = self.load({ROLE: legacy_role, ID: legacy_id()})
        self.assertEqual((state['persistent'], state['active'], state['error']), (0, 0, 0))
        self.assertEqual(state['record'][1], 7)
        self.assertEqual(state['record'][3], options)
        self.assertEqual(state['effective'], (11, 22))
        self.assertEqual(state['legacy'], 1)

    def test_physical_tombstone_beats_old_override_and_legacy_import_is_not_written(self):
        _, imported = self.load({A: record(flags=0), ID: legacy_id()})
        self.assertEqual(imported['effective'], (11, 22))
        self.assertEqual(imported['record'][12], 0)
        _, cleared = self.load({A: record(flags=1), ID: legacy_id()})
        self.assertEqual(cleared['effective'], PHYSICAL)
        self.assertEqual(cleared['legacy'], 0)

    def test_newer_removed_role_never_activates_or_rolls_back_to_old_cat(self):
        _, state = self.load({A: record(1, flags=3, low=55, high=66), B: record(2, role=1)})
        self.assertEqual(state['error'], 2)
        self.assertEqual(state['record'][2] & 255, 0)
        self.assertEqual(state['effective'], PHYSICAL)
        self.assertEqual(state['persistent'], 0)

    def test_power_and_option_validation_preserves_legacy_set(self):
        machine = self.instance()
        powers = {-40, -20, -16, -12, -8, -4, 0, 2, 3, 4, 5, 6, 7, 8}
        for power in range(-128, 128):
            self.assertEqual(bool(machine.call('cat_power_valid', power & 0xffffffff)), power in powers)
        for power in (0x7fffffff, 0x80000000, 0xffffffff, 0x10000000):
            self.assertFalse(machine.call('cat_power_valid', power))
        for phase in (0, 1, 700, 750, 800, 1500, 2047):
            for enabled in (False, True):
                for plan in range(16):
                    value = 0x13d | (phase << 16) | (plan << 27) | (int(enabled) << 31)
                    expected = (phase in (0, 750) if enabled else phase == 0) and (plan == 0 or 8 <= plan <= 14)
                    self.assertEqual(bool(machine.call('cat_options_valid', value)), expected, (phase, enabled, plan))

    def test_dirty_tail_is_not_misclassified_as_unused_store(self):
        _, state = self.load({A+1024: b'\0', ID: legacy_id()})
        self.assertEqual(state['error'], 1)
        self.assertEqual(state['effective'], PHYSICAL)

    def test_public_snapshot_is_published_atomically_after_all_validation(self):
        for mask in (0, 1):
            machine = self.instance({A: record(flags=3, low=55, high=66)})
            base = machine.call('cat_config_current')
            pointer = machine.address('published_config')
            self.assertEqual(pointer % 4, 0)
            machine.uc.mem_write(base, b'\xa5'*96)
            machine.uc.reg_write(UC_ARM_REG_PRIMASK, mask)
            machine.clean_cpu = machine.uc.context_save()
            observations, publication = [], []
            slots = machine.address('config_slots')
            def observe(uc, access, address, size, value, user):
                if slots <= address < slots+192 or address == pointer:
                    current = int.from_bytes(uc.mem_read(pointer, 4), 'little') or slots
                    observations.append(bytes(uc.mem_read(current, 96)))
                    self.assertEqual(uc.reg_read(UC_ARM_REG_PRIMASK), mask)
                if address == pointer: publication.append((address, size))
            machine.uc.hook_add(UC_HOOK_MEM_WRITE, observe)
            for sequence, low, high in ((1, 55, 66), (2, 77, 88)):
                before = bytes(machine.uc.mem_read(machine.call('cat_config_current'), 96))
                observations.clear()
                machine.uc.mem_write(A, record(sequence, flags=3, low=low, high=high))
                machine.call('cat_config_load')
                self.assertEqual(set(observations), {before})
                self.assertEqual(machine.uc.reg_read(UC_ARM_REG_PRIMASK), mask)
                words = struct.unpack('<24I', machine.uc.mem_read(machine.call('cat_config_current'), 96))
                self.assertEqual(words[22:24], (low, high))
            self.assertEqual(publication, [(pointer, 4)]*2)

    # WCF2-FIRST-WRITE-001

    LEGACY_OPTIONS = 0x13d | 0x80000000 | (750 << 16)

    def legacy_pages(self):
        words = (0x31465257, 0x100, self.LEGACY_OPTIONS, 7)
        return {ROLE: struct.pack('<8I', *(x for w in words for x in (w, w ^ 0xffffffff))), ID: legacy_id()}

    def assert_legacy(self, state):
        self.assertEqual((state['error'], state['persistent'], state['active'], state['legacy']), (0, 0, 0, 1))
        self.assertEqual((state['record'][1], state['record'][2] >> 8 & 255, state['record'][3]),
                         (7, 1, self.LEGACY_OPTIONS))
        self.assertEqual(state['effective'], (11, 22))

    def test_first_write_cut_at_any_bit_keeps_legacy_settings(self):
        generator = random.Random(20261201)
        new = record(8, board=1, power=-4, options=0x82ee013d, flags=3, low=55, high=66)
        for word in range(16):
            value = int.from_bytes(new[4*word:4*word+4], 'little')
            for attempt in range(24):
                torn = value | generator.getrandbits(32)
                if attempt == 0: torn = 0xffffffff
                if attempt == 1: torn = value
                content = new[:4*word]+struct.pack('<I', torn)
                _, state = self.load({**self.legacy_pages(), A: content})
                with self.subTest(word=word, torn=hex(torn)):
                    if word == 15 and torn == value:
                        self.assertEqual(struct.pack('<16I', *state['record']), new)
                        self.assertEqual((state['error'], state['persistent']), (0, 1))
                    else:
                        self.assert_legacy(state)

    def test_first_write_cut_without_legacy_pages_is_a_normal_fresh_dongle(self):
        new = record(1, flags=3, low=55, high=66)
        for words in range(1, 16):
            _, state = self.load({A: new[:4*words]})
            self.assertEqual((state['error'], state['persistent'], state['active'], state['legacy']), (0, 0, 0, 0))
            self.assertEqual(state['effective'], PHYSICAL)

    def test_damage_that_a_first_write_cannot_leave_is_still_reported(self):
        new = record(8, board=1, flags=3, low=55, high=66)
        cases = {'complete record, CRC of other contents': {A: new[:40]+b'\0'+new[41:]},
                 'cleared magic bit': {A: bytes([new[0] & 0xfe])+new[1:32]},
                 'commit lost a set bit': {A: new[:60]+bytes(4)},
                 'tail is not blank': {A: new[:32]+b'\xff'*200+b'\0'},
                 'other page is not blank': {A: new[:32], B: b'\0'},
                 'first write never goes to B': {B: new[:32]},
                 'foreign bytes': {A: b'littlefs'+b'\xff'*24}}
        # A partial commit word counts only over a correct CRC.
        partial = (int.from_bytes(new[60:], 'little') | 0x0f0f0f0f).to_bytes(4, 'little')
        cases['partial commit over a damaged record'] = {A: b''.join((new[:40], b'\0', new[41:60], partial))}
        for name, pages in cases.items():
            with self.subTest(case=name):
                _, state = self.load({**self.legacy_pages(), **pages})
                self.assertEqual(state['error'], 1)
                self.assertEqual((state['effective'], state['persistent'], state['record'][12]), (PHYSICAL, 0, 1))

    def test_an_older_complete_record_wins_over_an_unfinished_newer_one(self):
        old, new = record(5, flags=3, low=55, high=66), record(6, flags=3, low=77, high=88)
        for words in range(16):
            _, state = self.load({**self.legacy_pages(), A: old, B: new[:4*words]})
            self.assertEqual((state['error'], state['active'], state['effective']), (0, A, (55, 66)))
            _, state = self.load({**self.legacy_pages(), B: old, A: new[:4*words]})
            self.assertEqual((state['error'], state['active'], state['effective']), (0, B, (55, 66)))
