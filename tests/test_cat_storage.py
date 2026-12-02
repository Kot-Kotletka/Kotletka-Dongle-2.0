"""Source ARM integration: WCF2 + recovery journal + the actual NVMC worker.
Flash/timer/voltage are modeled; no device handles, pairing commands or RF claim.
"""
import hashlib
import random
import struct
import unittest

import probe
from test_cat_flash import FlashRig, TIMER
from test_cat_config import record, legacy_id, PHYSICAL
from test_cat_journal import record as journal_record

A, B, JA, JB, LEGACY, ID = 0x54000, 0x55000, 0x57000, 0x58000, 0x53000, 0x56000
IDLE, RECOVERING, ERASING, WRITING, RESET_REQUIRED, ERROR = range(6)
DESIRED = 0x20002000


class StorageRig(FlashRig):
    def __init__(self, elf, pages=None):
        super().__init__(elf)
        self.uc.mem_map(0x10000000, 0x1000)
        self.uc.mem_write(0x100000a4, struct.pack('<2I', *PHYSICAL))
        self.put(TIMER+0x304, 0); self.put(0xe000e100, 0)
        for address, content in (pages or {}).items(): self.uc.mem_write(address, bytes(content))
        self.call('cat_storage_open', instruction_limit=3000000)

    def runtime(self):
        assert self.call('cat_storage_end_boot')
        self.put(TIMER+0x304, 1 << 16); self.put(0xe000e100, 1 << 26)

    def stage(self, desired, reset=False):
        self.uc.mem_write(DESIRED, desired)
        return self.call('cat_storage_stage', DESIRED, int(reset))

    def state(self): return self.call('cat_storage_status')
    def config(self): return bytes(self.uc.mem_read(self.call('cat_config_current'), 64))
    def snapshot(self):
        return {0x53000: bytes(self.uc.mem_read(0x53000, 0x6000)),
                0xd9000: bytes(self.uc.mem_read(0xd9000, 0x2000))}

    def finish(self, inspect=None):
        for _ in range(600):
            if self.state() not in (RECOVERING, ERASING, WRITING): return
            self.call('cat_storage_service', instruction_limit=3000000)
            if inspect: inspect(self)
        raise AssertionError('Storage transaction did not finish in model')


class CatStorage(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.elf = probe.link('cat_storage', 'cat_flash_probe.ld', (
            'firmware/cat_config.c', 'firmware/cat_journal.c', 'firmware/cat_flash.c',
            'firmware/cat_storage.c', 'tests/fixtures/cat_flash_probe.c'), libraries=True)

    def rig(self, pages=None): return StorageRig(self.elf, pages)

    def test_boot_without_pending_work_does_not_write_or_migrate(self):
        machine = self.rig({A: record(5), ID: legacy_id(), LEGACY: b'L'*4096})
        before = machine.snapshot()
        self.assertEqual(machine.state(), IDLE)
        machine.finish(); machine.runtime()
        self.assertEqual(machine.snapshot(), before)
        self.assertFalse(machine.writes)

    def test_staged_identity_is_never_visible_before_complete_commit(self):
        old = record(8, flags=3, low=11, high=22)
        desired = record(0, flags=3, low=33, high=44, options=0x82ee013d)
        machine = self.rig({A: old, B: record(7), JA: journal_record(0)})
        machine.runtime(); self.assertTrue(machine.stage(desired))
        self.assertFalse(machine.stage(old))
        def inspect(current):
            if current.state() in (ERASING, WRITING): self.assertEqual(current.config(), old)
            self.assertEqual(bytes(current.uc.mem_read(A, 64)), old)
        machine.finish(inspect)
        self.assertEqual(machine.state(), IDLE)
        self.assertEqual(machine.config(), record(9, flags=3, low=33, high=44, options=0x82ee013d))
        self.assertEqual(machine.bad_busy_fetches, [])

    def test_reset_transaction_never_reopens_store_before_reset(self):
        machine = self.rig({A: record(1), JA: journal_record(0)})
        machine.runtime(); self.assertTrue(machine.stage(record(0, board=1), reset=True))
        machine.finish()
        self.assertEqual(machine.state(), RESET_REQUIRED)
        self.assertFalse(machine.stage(record(0, board=0)))
        self.assertFalse(machine.stage(record(0, board=1)))
        reboot = self.rig(machine.snapshot())
        self.assertEqual(reboot.state(), IDLE)
        self.assertEqual(reboot.config(), record(2, board=1))

    def test_noop_and_invalid_commands_do_not_wear_flash(self):
        machine = self.rig({A: record(1), JA: journal_record(0)})
        machine.runtime(); before = machine.snapshot()
        self.assertTrue(machine.stage(record(999)))
        self.assertEqual(machine.state(), IDLE)
        for bad in (record(role=1), record(power=1), record(options=0x8001013d), record(flags=2)):
            self.assertFalse(machine.stage(bad))
        self.assertEqual(machine.snapshot(), before)
        self.assertFalse(machine.writes)

    def test_legacy_override_is_migrated_only_by_an_explicit_transaction(self):
        legacy = legacy_id(11, 22)
        machine = self.rig({A: record(9), ID: legacy, JA: journal_record(0)})
        self.assertEqual(struct.unpack('<16I', machine.config())[12], 0)
        machine.runtime(); machine.stage(record(0, options=0x82ee013d)); machine.finish()
        self.assertEqual(machine.config(), record(10, options=0x82ee013d, flags=3, low=11, high=22))
        self.assertEqual(bytes(machine.uc.mem_read(ID, len(legacy))), legacy)

    def test_repair_newer_removed_role_and_sequence_wrap(self):
        for current in (100, 0xffffffff):
            machine = self.rig({A: record(current-1), B: record(current, role=1), JA: journal_record(0)})
            machine.runtime(); self.assertTrue(machine.stage(record(0, flags=1))); machine.finish()
            expected = record((current+1) & 0xffffffff, flags=1)
            self.assertEqual(machine.config(), expected)
            self.assertEqual(self.rig(machine.snapshot()).config(), expected)

    def test_boot_barrier_recovers_only_validated_target_before_key_readers(self):
        old = record(3)
        machine = self.rig({A: old, B: b'\0'*4096, JA: journal_record(4, B), 0xd9000: b'K'*4096})
        self.assertEqual(machine.state(), RECOVERING)
        self.assertFalse(machine.call('cat_storage_end_boot'))
        self.assertFalse(machine.stage(record(0, board=1)))
        machine.finish()
        self.assertEqual(machine.state(), IDLE)
        self.assertTrue(machine.call('cat_storage_end_boot'))
        self.assertEqual(bytes(machine.uc.mem_read(B, 4096)), b'\xff'*4096)
        self.assertEqual(bytes(machine.uc.mem_read(0xd9000, 4096)), b'K'*4096)
        self.assertEqual(machine.config(), old)
        # A complete commit word: this once was a journal, so it stays closed.
        broken = self.rig({JA: b'\0'+journal_record(4, B)[1:]})
        self.assertEqual(broken.state(), ERROR)
        self.assertFalse(broken.call('cat_storage_end_boot'))
        self.assertFalse(broken.stage(record()))
        self.assertFalse(broken.writes)

    def test_power_cuts_across_actual_journal_flash_and_wcf2_transaction(self):
        old = record(8, flags=3, low=11, high=22)
        new = record(9, flags=3, low=33, high=44, options=0x82ee013d)
        machine = self.rig({A: old, B: record(7), JA: journal_record(0),
                            ID: legacy_id(), 0xd9000: b'K'*4096, 0xda000: b'Q'*4096})
        machine.runtime(); machine.stage(new)
        snapshots = {}
        def inspect(current):
            snapshot = current.snapshot()
            digest = hashlib.sha256(b''.join(snapshot.values())).digest()
            snapshots[digest] = snapshot
        inspect(machine); machine.finish(inspect)
        self.assertGreater(len(snapshots), 20)
        for index, snapshot in enumerate(snapshots.values()):
            with self.subTest(power_cut=index):
                reboot = self.rig(snapshot)
                reboot.finish()
                self.assertEqual(reboot.state(), IDLE)
                self.assertIn(reboot.config(), (old, new))
                self.assertTrue(reboot.call('cat_storage_end_boot'))
                self.assertEqual(bytes(reboot.uc.mem_read(0xd9000, 4096)), b'K'*4096)
                self.assertEqual(bytes(reboot.uc.mem_read(0xda000, 4096)), b'Q'*4096)
                self.assertEqual(bytes(reboot.uc.mem_read(ID, 32)), legacy_id())

    def test_voltage_failure_preserves_confirmed_settings_and_blocks_new_command(self):
        old = record(2)
        machine = self.rig({A: old, JA: journal_record(0)})
        machine.runtime(); machine.stage(record(0, board=1))
        machine.put(0x40000108, 1)
        machine.finish()
        self.assertEqual(machine.state(), ERROR)
        self.assertEqual(machine.config(), old)
        self.assertFalse(machine.stage(record(0, options=0x82ee013d)))
        self.assertEqual(bytes(machine.uc.mem_read(A, 64)), old)

    # JOURNAL-RESET-001 and WCF2-FIRST-WRITE-001 with the real NVMC worker.

    KEYS = {0xd9000: b'K'*4096, 0xda000: b'Q'*4096}

    def assert_outside_untouched(self, machine, pages):
        for address, content in {**self.KEYS, **pages}.items():
            self.assertEqual(bytes(machine.uc.mem_read(address, len(content))), content, hex(address))

    @staticmethod
    def legacy_role(options=0x8000013d | (750 << 16)):
        return struct.pack('<8I', *(x for w in (0x31465257, 0x100, options, 7) for x in (w, w ^ 0xffffffff)))

    @staticmethod
    def torn(before, after, randomizer):
        """Any mixture of the changed bits; unchanged bits stay."""
        result = {}
        for address, old in before.items():
            new = after[address]
            result[address] = old if old == new else bytes(
                o if o == n else o ^ ((o ^ n) & randomizer.getrandbits(8)) for o, n in zip(old, new))
        return result

    def test_foreign_journal_pages_are_cleared_before_radio_and_settings_survive(self):
        saved = record(8, flags=3, low=11, high=22)
        noise = bytes(random.Random(1).getrandbits(8) for _ in range(4096))
        for pages in ({JA: b'bad'}, {JB: noise}, {JA: noise, JB: bytes(4096)}):
            machine = self.rig({A: saved, **self.KEYS, **pages})
            self.assertEqual(machine.state(), RECOVERING)
            self.assertFalse(machine.call('cat_storage_end_boot'))
            machine.finish()
            self.assertEqual(machine.state(), IDLE)
            self.assertEqual(machine.parts, 85*len(pages))
            self.assertEqual({a for a, _, _ in machine.writes if 0x53000 <= a < 0x59000 or a >= 0xd9000 and a < 0xdb000}, set())
            self.assertEqual(bytes(machine.uc.mem_read(JA, 8192)), b'\xff'*8192)
            self.assert_outside_untouched(machine, {A: saved})
            self.assertEqual(machine.config(), saved)
            machine.runtime()
            self.assertTrue(machine.stage(record(0, board=1)))
            machine.finish()
            self.assertEqual(machine.state(), IDLE)
            self.assertEqual(machine.config(), record(9, board=1))

    def test_reset_with_undervoltage_stays_closed_and_the_next_boot_finishes_it(self):
        saved = record(8, flags=3, low=11, high=22)
        machine = self.rig({A: saved, JA: b'bad', **self.KEYS})
        machine.put(0x40000108, 1); machine.finish()
        self.assertEqual(machine.state(), ERROR)
        self.assertFalse(machine.call('cat_storage_end_boot'))
        self.assertEqual((machine.call('cat_flash_last_error'), machine.call('cat_journal_error')), (4, 3))
        reboot = self.rig(machine.snapshot()); reboot.finish()
        self.assertEqual((reboot.state(), reboot.config()), (IDLE, saved))

    def test_first_save_ever_survives_a_power_cut_at_any_flash_change(self):
        for legacy in ({}, {LEGACY: self.legacy_role(), ID: legacy_id(11, 22)}):
            for journal in ({}, {JA: b'bad'}, {JA: journal_record(0)}):
                machine = self.rig({**legacy, **self.KEYS, **journal})
                machine.finish(); machine.runtime()
                before = machine.config()
                desired = record(0, board=1, power=4, options=0x82ee013d)
                self.assertTrue(machine.stage(desired))
                states = [machine.snapshot()]
                def inspect(current):
                    if current.snapshot() != states[-1]: states.append(current.snapshot())
                machine.finish(inspect)
                after = machine.config()
                self.assertEqual(machine.state(), IDLE)
                self.assertGreater(len(states), 25)
                randomizer = random.Random(len(journal) << 4 | len(legacy))
                cuts = list(states)
                for old, new in zip(states, states[1:]):
                    cuts += [self.torn(old, new, randomizer) for _ in range(3)]
                for number, snapshot in enumerate(cuts):
                    with self.subTest(legacy=bool(legacy), journal=bool(journal), cut=number):
                        reboot = self.rig(snapshot); reboot.finish()
                        self.assertEqual(reboot.state(), IDLE)
                        self.assertTrue(reboot.call('cat_storage_end_boot'))
                        self.assertIn(reboot.config(), (before, after))
                        self.assert_outside_untouched(reboot, legacy)
                        if reboot.config() == before:
                            # The retry is an ordinary save with the same result.
                            reboot.runtime()
                            self.assertTrue(reboot.stage(desired)); reboot.finish()
                            self.assertEqual((reboot.state(), reboot.config()), (IDLE, after))

    def test_damaged_journal_names_the_cause_and_writes_nothing(self):
        machine = self.rig({A: record(8), JA: b'\0'+journal_record(4, B)[1:], **self.KEYS})
        self.assertEqual((machine.state(), machine.call('cat_storage_error')), (ERROR, 1))
        self.assertEqual((machine.call('cat_journal_error'), machine.call('cat_flash_last_error')), (1, 0))
        self.assertFalse(machine.writes)

    def test_refused_flash_work_is_reported_as_such(self):
        machine = self.rig({A: record(8), JA: journal_record(0)})
        machine.runtime(); self.assertTrue(machine.stage(record(0, board=1)))
        machine.put(TIMER+0x304, 0)
        machine.finish()
        self.assertEqual(machine.state(), ERROR)
        self.assertEqual((machine.call('cat_flash_last_error'), machine.call('cat_journal_error')), (8, 3))
        self.assertEqual(machine.call('cat_flash_status'), 0, 'The worker itself stays usable for a reboot')
