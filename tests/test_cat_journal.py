"""Actual source-built ARM journal; modeled flash/power cuts, not NVMC timing."""
import random
import struct
import unittest
import zlib
from unicorn import UC_HOOK_MEM_WRITE

import probe
from native_elf import NativeArm

A, B, TARGET, OTHER = 0x57000, 0x58000, 0xd9000, 0xda000
ERASED = b'\xff'*4096
IDLE, RECOVERY, BUSY, ERROR, COPY_READY, RESET = range(6)
NO_VALID_RECORD, IO_FAILED, VERIFY_FAILED = 1, 3, 4
NONE, PROGRAM, ERASE = range(3)
RANGES = ((0x53000, 0x6000), (0xd9000, 0x2000))


def record(sequence, target=0, operation=None):
    words = [0x314a4357, sequence, int(bool(target)) if operation is None else operation,
             target, target ^ 0xffffffff, 0]
    crc = zlib.crc32(struct.pack('<6I', *words))
    return struct.pack('<8I', *words, crc, 0x434d4954)


class Rig(NativeArm):
    def __init__(self, elf, pages=None):
        super().__init__(elf)
        for address, size in RANGES:
            self.uc.mem_map(address, size)
            self.uc.mem_write(address, b'\xff'*size)
        for address, data in (pages or {}).items():
            self.uc.mem_write(address, bytes(data))
        self.source_flash_writes = []
        self.reset = False
        for address, size in RANGES:
            self.uc.hook_add(UC_HOOK_MEM_WRITE, self._source_write, begin=address, end=address+size-1)
        self.call('cat_journal_open', instruction_limit=3000000)
        self.events = []

    def _source_write(self, uc, access, address, size, value, user):
        self.source_flash_writes.append(address)

    def snapshot(self):
        return {a: bytes(self.uc.mem_read(a, size)) for a, size in RANGES}

    def status(self): return self.call('cat_journal_status')
    def target(self): return self.call('cat_journal_pending_target')

    def next(self):
        self.call('cat_journal_next', 0x20001000)
        return struct.unpack('<3I', self.uc.mem_read(0x20001000, 12))

    def perform(self, request):
        kind, address, value = request
        if kind == PROGRAM:
            old = int.from_bytes(self.uc.mem_read(address, 4), 'little')
            assert old == 0xffffffff, 'Journal must program each word at most once'
            self.uc.mem_write(address, value.to_bytes(4, 'little'))
        elif kind == ERASE:
            assert address in (A, B, 0x54000, 0x55000, TARGET, OTHER)
            assert not self.reset or address in (A, B), 'A reset may touch only the journal itself'
            self.uc.mem_write(address, ERASED)
        else:
            raise AssertionError(request)
        self.events.append(request)

    def finish(self, snapshots=None, expected=IDLE):
        for _ in range(40):
            request = self.next()
            if request[0] == NONE:
                assert self.status() == expected, self.status()
                return
            if snapshots is not None: snapshots.append((self.snapshot(), request))
            self.perform(request)
            if snapshots is not None: snapshots.append((self.snapshot(), None))
            self.call('cat_journal_ack', 1)
        raise AssertionError('Unbounded journal transaction')


class CatJournal(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.elf = probe.link('cat_journal', 'cat_config_probe.ld', (
            'firmware/cat_config.c', 'firmware/cat_journal.c'))

    def rig(self, pages=None): return Rig(self.elf, pages)

    def preserved_pages(self):
        return {0x53000: b'R'*4096, 0x54000: b'A'*4096, 0x55000: b'B'*4096,
                0x56000: b'I'*4096, OTHER: b'K'*4096}

    def assert_preserved(self, machine):
        for address, value in self.preserved_pages().items():
            self.assertEqual(bytes(machine.uc.mem_read(address, len(value))), value, hex(address))
        self.assertEqual(machine.source_flash_writes, [], 'Policy module must not bypass worker IO')

    def test_empty_boot_reads_only_and_targets_are_strictly_whitelisted(self):
        unopened = NativeArm(self.elf)
        self.assertEqual(unopened.call('cat_journal_status'), ERROR)
        self.assertFalse(unopened.call('cat_journal_erase_begin', TARGET))
        self.assertFalse(unopened.call('cat_journal_recover_begin'))
        machine = self.rig()
        self.assertEqual(machine.status(), IDLE)
        self.assertEqual(machine.next()[0], NONE)
        for target in (0, 0x26000, 0x53000, 0x56000, A, B, 0xd8000, TARGET+1, 0xe0000):
            self.assertFalse(machine.call('cat_journal_erase_begin', target), hex(target))
            self.assertEqual(machine.status(), IDLE)
        for target in (0x54000, 0x55000, TARGET, OTHER):
            self.assertTrue(machine.call('cat_journal_target_allowed', target))

    def test_intent_is_durable_before_erase_and_done_before_unblocking(self):
        machine = self.rig({**self.preserved_pages(), TARGET: b'T'*4096})
        self.assertTrue(machine.call('cat_journal_erase_begin', TARGET))
        self.assertFalse(machine.call('cat_journal_erase_begin', OTHER))
        for _ in range(40):
            request = machine.next()
            self.assertEqual(machine.next(), request, 'Poll must not advance an outstanding write')
            if request[0] == NONE: break
            reboot = self.rig(machine.snapshot())
            if request == (ERASE, TARGET, 0):
                self.assertEqual((reboot.status(), reboot.target()), (RECOVERY, TARGET))
            self.assertEqual(machine.status(), BUSY)
            machine.perform(request)
            machine.call('cat_journal_ack', 1)
        self.assertEqual(machine.status(), IDLE)
        self.assertEqual(bytes(machine.uc.mem_read(TARGET, 4096)), ERASED)
        self.assert_preserved(machine)
        self.assertEqual(self.rig(machine.snapshot()).status(), IDLE)

    def recover_and_check(self, snapshot):
        machine = self.rig(snapshot)
        self.assertIn(machine.status(), (IDLE, RECOVERY))
        if machine.status() == RECOVERY:
            self.assertEqual(machine.target(), TARGET)
            self.assertTrue(machine.call('cat_journal_recover_begin'))
            machine.finish()
            self.assertEqual(bytes(machine.uc.mem_read(TARGET, 4096)), ERASED)
        self.assertEqual(machine.status(), IDLE)
        self.assert_preserved(machine)
        # A later legitimate key write must not be erased by an old intent.
        machine.uc.mem_write(TARGET, b'N'*25)
        reboot = self.rig(machine.snapshot())
        self.assertEqual(reboot.status(), IDLE)
        self.assertFalse(reboot.call('cat_journal_recover_begin'))
        self.assertEqual(reboot.next()[0], NONE)
        self.assertEqual(bytes(reboot.uc.mem_read(TARGET, 25)), b'N'*25)

    def test_power_cut_before_after_each_word_and_erase_with_previous_checkpoint(self):
        machine = self.rig({**self.preserved_pages(), TARGET: b'T'*4096, A: record(50)})
        machine.call('cat_journal_erase_begin', TARGET)
        snapshots = []
        machine.finish(snapshots)
        for index, (snapshot, _) in enumerate(snapshots):
            with self.subTest(cut=index): self.recover_and_check(snapshot)

    def test_torn_word_and_partial_erase_at_every_transaction_boundary(self):
        machine = self.rig({**self.preserved_pages(), TARGET: b'T'*4096, A: record(50)})
        machine.call('cat_journal_erase_begin', TARGET)
        snapshots = []
        machine.finish(snapshots)
        for index, (snapshot, request) in enumerate(snapshots):
            if request is None: continue
            kind, address, value = request
            for seed in range(4):
                changed = self.rig(snapshot)
                randomizer = random.Random((index << 8) | seed)
                if kind == PROGRAM:
                    # Any subset of intended 1->0 transitions; no assumed word atomicity.
                    partial = value | randomizer.getrandbits(32)
                    changed.uc.mem_write(address, struct.pack('<I', partial))
                else:
                    old = bytes(changed.uc.mem_read(address, 4096))
                    changed.uc.mem_write(address, bytes(v | randomizer.getrandbits(8) for v in old))
                with self.subTest(operation=index, pattern=seed):
                    self.recover_and_check(changed.snapshot())

    def test_recycling_old_bank_cannot_resurrect_a_finished_erase(self):
        pages = {**self.preserved_pages(), TARGET: b'T'*4096,
                 A: b''.join(record(i) for i in range(128)),
                 B: b''.join(record(128+i, TARGET if i == 127 else 0) for i in range(128))}
        machine = self.rig(pages)
        self.assertEqual(machine.status(), RECOVERY)
        machine.call('cat_journal_recover_begin')
        snapshots = []
        machine.finish(snapshots)
        self.assertIn((ERASE, A, 0), machine.events)
        self.assertNotIn((ERASE, B, 0), machine.events)
        for index, (snapshot, request) in enumerate(snapshots):
            with self.subTest(cut=index): self.recover_and_check(snapshot)
            if request == (ERASE, A, 0):
                for prefix in (0, 1, 31, 32, 100, 2048, 4095, 4096):
                    damaged = self.rig(snapshot)
                    damaged.uc.mem_write(A, b'\xff'*prefix)
                    with self.subTest(partial_bank_erase=prefix):
                        self.recover_and_check(damaged.snapshot())

    def test_sequence_wrap_and_torn_tail_slot_are_not_reused(self):
        machine = self.rig({A: record(0xffffffff)+record(0)+b'X'*20, TARGET: b'T'*4096})
        self.assertEqual(machine.status(), IDLE)
        machine.call('cat_journal_erase_begin', TARGET)
        first = machine.next()
        self.assertEqual(first[1], A+96)
        machine.finish()
        self.assertEqual(self.rig(machine.snapshot()).status(), IDLE)

    def test_corruption_without_valid_checkpoint_and_ambiguous_metadata_fail_closed(self):
        for pages in ({A: record(1, TARGET), B: record(1, OTHER)},
                      {A: record(1), B: record(0x80000001)}):
            machine = self.rig(pages)
            self.assertEqual(machine.status(), ERROR)
            self.assertFalse(machine.call('cat_journal_recover_begin'))
            self.assertFalse(machine.call('cat_journal_erase_begin', TARGET))
            self.assertEqual(machine.next()[0], NONE)
        valid = record(1, TARGET)
        for index in range(32):
            damaged = bytearray(valid); damaged[index] ^= 1
            machine = self.rig({A: damaged})
            # Byte 28: one commit bit not yet programmed is the one difference
            # from a complete first record which its own write can leave.
            self.assertEqual(machine.status(), RESET if index == 28 else ERROR, index)

    def test_failed_or_false_successful_io_blocks_further_writes(self):
        for success in (False, True):
            machine = self.rig({A: record(10), TARGET: b'T'*4096})
            machine.call('cat_journal_erase_begin', TARGET)
            machine.next()
            # No actual write even if driver claims success.
            machine.call('cat_journal_ack', int(success))
            self.assertEqual(machine.status(), ERROR)
            self.assertEqual(machine.next()[0], NONE)
            self.assertEqual(bytes(machine.uc.mem_read(TARGET, 4096)), b'T'*4096)
        machine = self.rig({A: record(10, TARGET), TARGET: b'T'*4096})
        machine.call('cat_journal_recover_begin')
        self.assertEqual(machine.next(), (ERASE, TARGET, 0))
        machine.uc.mem_write(TARGET, ERASED[:4092])
        machine.call('cat_journal_ack', 1)
        self.assertEqual(machine.status(), ERROR)
        self.assertEqual(self.rig(machine.snapshot()).status(), RECOVERY)

    def test_first_ever_torn_intent_never_erases_unidentified_data(self):
        complete = record(1, TARGET)
        for words in range(8):
            machine = self.rig({A: complete[:4*words], TARGET: b'T'*4096})
            self.assertEqual(machine.status(), RESET if words else IDLE)
            self.assertEqual(machine.next()[0], NONE)
            if words: self.reset_and_check(machine)
            self.assertEqual(bytes(machine.uc.mem_read(TARGET, 4096)), b'T'*4096)

    def test_repeated_transactions_power_cuts_and_multiple_bank_rotations(self):
        randomizer = random.Random(20261016)
        machine = self.rig({A: record(0), **self.preserved_pages(), TARGET: b'T'*4096})
        for operation in range(180):
            self.assertEqual(machine.status(), IDLE)
            machine.uc.mem_write(TARGET, bytes([operation])*4096)
            self.assertTrue(machine.call('cat_journal_erase_begin', TARGET))
            cuts_left = 5
            for step in range(160):
                request = machine.next()
                if request[0] == NONE: break
                machine.perform(request)
                if cuts_left and randomizer.randrange(4) == 0:
                    cuts_left -= 1
                    # Reset loses RAM and IO completion, including DONE completion.
                    machine = self.rig(machine.snapshot())
                    if machine.status() == RECOVERY:
                        machine.call('cat_journal_recover_begin')
                    elif machine.status() == IDLE and bytes(machine.uc.mem_read(TARGET, 4096)) != ERASED:
                        # Intent was not committed: explicit caller retries its command.
                        machine.call('cat_journal_erase_begin', TARGET)
                else:
                    machine.call('cat_journal_ack', 1)
            self.assertEqual(machine.status(), IDLE, (operation, step))
            self.assertEqual(bytes(machine.uc.mem_read(TARGET, 4096)), ERASED)
            self.assert_preserved(machine)

    def test_clear_both_key_pages_is_one_recoverable_operation(self):
        machine = self.rig({A: record(50), TARGET: b'T'*4096, OTHER: b'O'*4096})
        self.assertTrue(machine.call('cat_journal_clear_keys_begin'))
        snapshots = []; machine.finish(snapshots)
        erases = [r for r in machine.events if r[0] == ERASE]
        self.assertEqual(erases, [(ERASE, TARGET, 0), (ERASE, OTHER, 0)])
        for snapshot, request in snapshots:
            reboot = self.rig(snapshot)
            if reboot.status() == RECOVERY:
                self.assertTrue(reboot.call('cat_journal_recover_begin')); reboot.finish()
                self.assertEqual(bytes(reboot.uc.mem_read(TARGET, 8192)), ERASED*2)
            else:
                self.assertEqual(reboot.status(), IDLE)
                content = bytes(reboot.uc.mem_read(TARGET, 8192))
                self.assertIn(content, (b'T'*4096+b'O'*4096, ERASED*2))

    def test_compaction_keeps_source_until_verified_copy_is_committed(self):
        ready = 4
        for destination, source in ((TARGET, OTHER), (OTHER, TARGET)):
            machine = self.rig({A: record(50), destination: b'X'*4096, source: b'K'*4096})
            self.assertFalse(machine.call('cat_journal_copy_commit'))
            self.assertTrue(machine.call('cat_journal_copy_begin', destination))
            snapshots = []; machine.finish(snapshots, expected=ready)
            self.assertEqual(machine.next()[0], NONE)
            self.assertFalse(machine.call('cat_journal_clear_keys_begin'))
            self.assertFalse(machine.call('cat_journal_erase_begin', source))
            self.assertEqual(bytes(machine.uc.mem_read(source, 4096)), b'K'*4096)
            # Cuts while writing the copy discard it; source remains complete.
            for length in (0, 1, 24, 25, 1024, 4096):
                machine.uc.mem_write(destination, b'N'*length)
                reboot = self.rig(machine.snapshot())
                self.assertEqual(reboot.target(), destination)
                reboot.call('cat_journal_recover_begin'); reboot.finish()
                self.assertEqual(bytes(reboot.uc.mem_read(source, 4096)), b'K'*4096)
                self.assertEqual(bytes(reboot.uc.mem_read(destination, 4096)), ERASED)
            self.assertTrue(machine.call('cat_journal_copy_commit'))
            snapshots = []; machine.finish(snapshots)
            for snapshot, request in snapshots:
                reboot = self.rig(snapshot)
                if reboot.status() == RECOVERY:
                    target = reboot.target()
                    self.assertIn(target, (source, destination))
                    reboot.call('cat_journal_recover_begin'); reboot.finish()
                    kept = source if target == destination else destination
                    self.assertEqual(bytes(reboot.uc.mem_read(kept, 4096)),
                                     (b'K' if kept == source else b'N')*4096)
                else:
                    self.assertEqual(reboot.status(), IDLE)
                    self.assertEqual(bytes(reboot.uc.mem_read(destination, 4096)), b'N'*4096)
            self.assertEqual(bytes(machine.uc.mem_read(source, 4096)), ERASED)

    def test_copy_and_pair_intents_validate_targets_and_operation_kind(self):
        machine = self.rig()
        for target in (0, 0x54000, 0x55000, A, B, TARGET+1):
            self.assertFalse(machine.call('cat_journal_copy_begin', target))
        for target, operation in ((0x54000, 2), (OTHER, 2), (TARGET, 3)):
            invalid = self.rig({A: record(1, target, operation)})
            self.assertEqual(invalid.status(), ERROR)
        ambiguous = self.rig({A: record(1, TARGET, 1), B: record(1, TARGET, 2)})
        self.assertEqual(ambiguous.status(), ERROR)

    # JOURNAL-RESET-001

    def reset_and_check(self, machine):
        """Finish a reset, then one ordinary transaction, on this flash only."""
        self.assertEqual(machine.status(), RESET)
        self.assertEqual(machine.target(), 0)
        self.assertEqual(machine.next()[0], NONE, 'Nothing may start without the owner of the worker')
        for name, argument in (('cat_journal_erase_begin', TARGET), ('cat_journal_copy_begin', TARGET),
                               ('cat_journal_clear_keys_begin', 0), ('cat_journal_copy_commit', 0)):
            self.assertFalse(machine.call(name, argument), name)
        dirty = [(ERASE, page, 0) for page in (A, B) if bytes(machine.uc.mem_read(page, 4096)) != ERASED]
        machine.reset = True
        self.assertTrue(machine.call('cat_journal_recover_begin'))
        self.assertFalse(machine.call('cat_journal_recover_begin'))
        machine.events.clear(); machine.finish()
        self.assertEqual(machine.events, dirty)
        self.assertEqual(bytes(machine.uc.mem_read(A, 8192)), ERASED*2)
        machine.reset = False
        reboot = self.rig(machine.snapshot())
        self.assertEqual((reboot.status(), reboot.target()), (IDLE, 0))
        reboot.call('cat_journal_erase_begin', OTHER); reboot.finish()
        self.assertEqual(bytes(reboot.uc.mem_read(A, 32)), record(1, OTHER))
        self.assertEqual(self.rig(reboot.snapshot()).status(), IDLE)

    def foreign(self):
        randomizer = random.Random(20261201)
        noise = bytes(randomizer.getrandbits(8) for _ in range(4096))
        # 0x08040200 is no journal word; a vector table, a littlefs block, text.
        return (b'X', bytes(4096), noise, b'\xff'*4095+b'\0', struct.pack('<I', 0x08040200)*1024,
                b'littlefs'+b'\xff'*100+b'abc', noise[:33])

    def test_bytes_of_a_former_application_are_cleared_from_the_journal_pages_only(self):
        contents = self.foreign()
        for index, content in enumerate(contents):
            for pages in ({A: content}, {B: content}, {A: content, B: contents[index-1]}):
                with self.subTest(content=index, pages=[hex(a) for a in pages]):
                    self.reset_and_check(self.rig({**self.preserved_pages(), TARGET: b'T'*4096, **pages}))
                    machine = self.rig({**self.preserved_pages(), TARGET: b'T'*4096, **pages})
                    machine.call('cat_journal_recover_begin'); machine.finish()
                    self.assert_preserved(machine)
                    self.assertEqual(bytes(machine.uc.mem_read(TARGET, 4096)), b'T'*4096)

    def test_reset_cut_anywhere_is_repeated_and_never_becomes_recovery_or_damage(self):
        first = record(1, 0x54000)
        starts = [{A: first[:4*n]} for n in (1, 2, 5, 7)]
        starts += [{A: first[:28]+struct.pack('<I', 0x434d4954 | 0x00f00f00)}]
        starts += [{A: self.foreign()[2]}, {B: self.foreign()[0]}, {A: self.foreign()[2], B: self.foreign()[4]}]
        for number, pages in enumerate(starts):
            machine = self.rig({**self.preserved_pages(), TARGET: b'T'*4096, **pages})
            self.assertEqual(machine.status(), RESET)
            machine.call('cat_journal_recover_begin')
            snapshots = []; machine.finish(snapshots)
            for cut, (snapshot, request) in enumerate(snapshots):
                variants = [snapshot]
                if request is not None:
                    for seed in range(12):
                        # A partial erase sets any subset of the missing bits.
                        randomizer = random.Random(seed << 16 | number << 8 | cut)
                        changed = self.rig(snapshot)
                        old = bytes(changed.uc.mem_read(request[1], 4096))
                        mask = [0xff, 0x0f, 0xf0, 0x55][seed & 3]
                        changed.uc.mem_write(request[1], bytes(v | randomizer.getrandbits(8) & mask for v in old))
                        variants.append(changed.snapshot())
                for variant, pages_then in enumerate(variants):
                    with self.subTest(start=number, cut=cut, variant=variant):
                        reboot = self.rig(pages_then)
                        self.assertIn(reboot.status(), (IDLE, RESET))
                        if reboot.status() == RESET:
                            reboot.reset = True
                            self.assertTrue(reboot.call('cat_journal_recover_begin')); reboot.finish()
                        self.assertEqual(bytes(reboot.uc.mem_read(A, 8192)), ERASED*2)
                        self.assert_preserved(reboot)
                        self.assertEqual(bytes(reboot.uc.mem_read(TARGET, 4096)), b'T'*4096)

    def test_first_record_cut_at_any_bit_is_reset_or_is_the_complete_intent(self):
        operations = [('cat_journal_erase_begin', target) for target in (0x54000, 0x55000, TARGET, OTHER)]
        operations += [('cat_journal_clear_keys_begin', 0), ('cat_journal_copy_begin', TARGET),
                       ('cat_journal_copy_begin', OTHER)]
        base = {**self.preserved_pages(), TARGET: b'T'*4096}
        for number, (name, target) in enumerate(operations):
            machine = self.rig(base)
            self.assertTrue(machine.call(name, target))
            for word in range(8):
                before = machine.snapshot()
                kind, address, value = machine.next()
                self.assertEqual(kind, PROGRAM)
                for seed in range(40):
                    partial = self.rig(before)
                    randomizer = random.Random(number << 16 | word << 8 | seed)
                    bits = randomizer.getrandbits(32) & randomizer.getrandbits(32) if seed & 1 else \
                        randomizer.getrandbits(32)
                    torn = value | bits
                    partial.uc.mem_write(address, struct.pack('<I', torn))
                    reboot = self.rig(partial.snapshot())
                    with self.subTest(operation=name, target=hex(target), word=word, seed=seed):
                        if word == 7 and torn == value: self.assertEqual(reboot.status(), RECOVERY)
                        else: self.assertIn(reboot.status(), (IDLE, RESET))
                        if reboot.status() == RESET:
                            reboot.reset = True
                            reboot.call('cat_journal_recover_begin'); reboot.finish()
                        if reboot.status() == IDLE: self.assert_preserved(reboot)
                        self.assertEqual(bytes(reboot.uc.mem_read(TARGET, 4096)), b'T'*4096)
                machine.perform((kind, address, value)); machine.call('cat_journal_ack', 1)
            self.assertEqual(machine.target(), target or TARGET)
            # From here on the intent is durable and the old rules apply.
            self.assertEqual(self.rig(machine.snapshot()).status(), RECOVERY)

    def test_anything_that_was_a_journal_stays_closed(self):
        history = record(1, TARGET)+record(2)+record(3, OTHER)+record(4)
        def damage(content, every=32, offset=0):
            changed = bytearray(content)
            for at in range(offset, len(content), every): changed[at] &= 0x3f if changed[at] & 0xc0 else 0xfe
            return bytes(changed)
        cases = {
            'every record damaged in CRC': {A: damage(history, offset=24)},
            'every record damaged in target': {A: damage(history, offset=19)},
            'commit damaged downwards': {A: damage(record(1, TARGET), offset=28)},
            'all magics damaged': {A: damage(history, offset=0)},
            'all commits damaged': {A: damage(history, offset=28)},
            'unfinished record which is not the first': {A: record(2)[:28]},
            'unfinished first record with an unknown target': {A: record(1, 0x26000)[:28]},
            'unfinished first record beside another slot': {A: record(1, TARGET)[:28]+ERASED[:4]+b'\0'},
            'unfinished first record beside bank B': {A: record(1, TARGET)[:28], B: b'\0'},
            'unfinished first record in bank B': {B: record(1, TARGET)[:28]},
            'first record with a cleared bit': {A: damage(record(1, TARGET)[:28], offset=8, every=64)},
            'magic only in the last slot': {A: ERASED[:4064]+record(9)[:4]},
            'commit only in the last slot of B': {A: bytes(64), B: ERASED[:4092]+record(9)[28:]},
        }
        for name, pages in cases.items():
            with self.subTest(case=name):
                machine = self.rig({**self.preserved_pages(), TARGET: b'T'*4096, **pages})
                self.assertEqual(machine.status(), ERROR)
                self.assertEqual(machine.call('cat_journal_error'), NO_VALID_RECORD)
                self.assertFalse(machine.call('cat_journal_recover_begin'))
                self.assertFalse(machine.call('cat_journal_erase_begin', TARGET))
                self.assertEqual(machine.next()[0], NONE)
                self.assert_preserved(machine)

    def test_failed_or_false_successful_reset_blocks_and_may_be_tried_again(self):
        for success, reason in ((False, IO_FAILED), (True, VERIFY_FAILED)):
            machine = self.rig({A: b'X', B: b'Y'})
            machine.call('cat_journal_recover_begin')
            self.assertEqual(machine.next(), (ERASE, A, 0))
            machine.call('cat_journal_ack', int(success)) # No actual erase.
            self.assertEqual((machine.status(), machine.call('cat_journal_error')), (ERROR, reason))
            self.assertEqual(machine.next()[0], NONE)
            self.assertEqual(self.rig(machine.snapshot()).status(), RESET)

    def test_a_valid_record_always_wins_over_the_reset(self):
        for noise in self.foreign():
            for bank, other in ((A, B), (B, A)):
                machine = self.rig({bank: record(77, TARGET), other: noise, TARGET: b'T'*4096})
                self.assertEqual((machine.status(), machine.target()), (RECOVERY, TARGET))
                machine.call('cat_journal_recover_begin'); machine.finish()
                self.assertNotIn((ERASE, bank, 0), machine.events)

    def test_status_before_open_reports_its_cause(self):
        unopened = NativeArm(self.elf)
        self.assertEqual(unopened.call('cat_journal_error'), 5)
        self.assertEqual(self.rig().call('cat_journal_error'), 0)
