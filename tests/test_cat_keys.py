"""Execute real CAT key writer/journal/NVMC with modeled peripheral boundaries.
No tracker/USB handles or claims about RF/silicon timing.
"""
import struct
import unittest
from unicorn import UC_HOOK_MEM_READ
from unicorn.arm_const import UC_ARM_REG_IPSR, UC_ARM_REG_PRIMASK

import probe
from test_cat_storage import StorageRig
from test_cat_config import record as config_record
from test_cat_journal import record as journal_record
from test_cat_flash import NVMC

A, B, JA, JB, SCRATCH = 0xd9000, 0xda000, 0x57000, 0x58000, 0x20003000
BLANK = b'\xff'*4096
DEVICE = b'device01'


def record(identity=DEVICE, key=b'K'*16): return b'\xf0' + identity + key
def page(records):
    content = b''.join(records)
    assert len(content) <= 4096
    return content + b'\xff'*(4096-len(content))


class KeyRig(StorageRig):
    def __init__(self, elf, pages=None, enter=True):
        self.page_parts = {}
        provided = pages or {}
        defaults = {A: BLANK, B: BLANK, 0x54000: config_record(1), JA: journal_record(0)}
        # A saved 8-KiB region already includes B; do not erase B afterward by
        # accidentally relying on dict replacement to change insertion order.
        initial = {address: content for address, content in defaults.items()
                   if not any(start <= address < start+len(data) for start, data in provided.items())}
        super().__init__(elf, {**initial, **provided})
        self.put(0x10000010, 4096)
        if enter:
            self.finish_recovery(); self.runtime()
            selected = int(bytes(self.uc.mem_read(B, 25)) != b'\xff'*25)
            self.write('air_pairing_store_page', selected, size=1)
            self.write('air_pairing_store_blank', int(bytes(self.uc.mem_read(A, 8192)) == BLANK*2), size=1)

    def write_hook(self, uc, access, address, size, value, user):
        if address == NVMC+0x518:
            count = self.page_parts.get(value, 0)
            if count % 85 == 0: self.complete_parts = self.parts + 85
            self.page_parts[value] = count+1
        super().write_hook(uc, access, address, size, value, user)

    def finish_recovery(self): StorageRig.finish(self)

    def submit(self, key, identity=DEVICE):
        self.uc.mem_write(SCRATCH, identity+key)
        return self.call('cat_keys_submit', SCRATCH, SCRATCH+8)

    def found(self, identity=DEVICE):
        self.uc.mem_write(SCRATCH, identity)
        result = self.call('air_pairing_store_find', SCRATCH)
        return bytes(self.uc.mem_read(result, 16)) if result else None

    def step(self):
        self.write('test_tick', self.word(self.address('test_tick'))+1)
        self.call('cat_storage_service', instruction_limit=3000000)
        self.call('cat_keys_service', instruction_limit=3000000)

    def finish(self, inspect=None):
        for _ in range(5000):
            if self.call('cat_keys_error') or not self.call('cat_keys_busy'): break
            self.step()
            if inspect: inspect(self)
        else: raise AssertionError('Key transaction exceeded its modeled bound')


class CatKeys(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.elf = probe.link('cat_keys', 'cat_flash_probe.ld', (
            'firmware/cat_config.c', 'firmware/cat_journal.c', 'firmware/cat_flash.c',
            'firmware/cat_storage.c', 'firmware/cat_keys.c', 'src/stock_pairing_store.c',
            'tests/fixtures/cat_flash_probe.c', 'tests/fixtures/cat_keys_probe.c'), libraries=True)

    def rig(self, pages=None, **kw): return KeyRig(self.elf, pages, **kw)

    def test_swi_submission_exposes_pending_key_without_flash_or_long_irq_work(self):
        machine = self.rig()
        machine.uc.mem_write(SCRATCH, DEVICE+b'N'*16)
        machine.uc.reg_write(UC_ARM_REG_IPSR, 37)
        machine.clean_cpu = machine.uc.context_save()
        machine.call('air_pairing_store_write', SCRATCH, SCRATCH+8)
        self.assertEqual(machine.snapshot()[A][:4096], BLANK)
        self.assertFalse(machine.writes)
        self.assertEqual(machine.found(), b'N'*16)
        self.assertTrue(machine.call('cat_keys_busy'))
        machine.uc.reg_write(UC_ARM_REG_IPSR, 0); machine.clean_cpu = machine.uc.context_save()
        machine.finish()
        self.assertFalse(machine.call('cat_keys_error'))
        self.assertEqual(bytes(machine.uc.mem_read(A, 25)), record(key=b'N'*16))

    def test_all_alignments_marker_last_maximum_two_programs_per_word_and_noop(self):
        machine = self.rig()
        counts = {}
        expected = []
        for generation in range(4):
            key = bytes([generation])*16
            start = len(machine.writes)
            self.assertTrue(machine.submit(key)); machine.finish()
            self.assertEqual(machine.call('cat_keys_error'), 0)
            expected.append(record(key=key))
            self.assertEqual(bytes(machine.uc.mem_read(A, 4096)), page(expected))
            writes = [address for address, _, _ in machine.writes[start:] if A <= address < A+4096]
            self.assertEqual(writes[-1], (A + 25*generation) & ~3)
            for address in writes: counts[address] = counts.get(address, 0)+1
        self.assertLessEqual(max(counts.values()), 2)
        before = list(machine.writes)
        machine.submit(key); machine.finish()
        self.assertEqual(machine.writes, before)

    def test_new_key_during_active_write_is_saved_after_old_snapshot(self):
        machine = self.rig(); machine.submit(b'1'*16)
        machine.step(); machine.step(); machine.step()
        machine.submit(b'2'*16)
        self.assertEqual(machine.found(), b'2'*16)
        machine.finish()
        self.assertEqual(bytes(machine.uc.mem_read(A, 50)), record(key=b'1'*16)+record(key=b'2'*16))
        reboot = self.rig(machine.snapshot())
        self.assertEqual(reboot.found(), b'2'*16)

    def test_cat_lookup_does_not_mask_radio_while_scanning_flash(self):
        machine = self.rig({A: page([record()])})
        masks = []
        machine.uc.hook_add(UC_HOOK_MEM_READ,
                            lambda uc, *args: masks.append(uc.reg_read(UC_ARM_REG_PRIMASK)),
                            begin=A, end=A+4095)
        self.assertEqual(machine.found(), b'K'*16)
        self.assertTrue(masks)
        self.assertEqual(set(masks), {0})

    def test_key_waits_for_config_transaction_and_survives_reset_required_barrier(self):
        for reset in (False, True):
            machine = self.rig()
            self.assertTrue(machine.stage(config_record(0, board=1), reset))
            self.assertTrue(machine.submit(b'N'*16)); machine.finish()
            self.assertEqual(machine.call('cat_keys_error'), 0)
            self.assertEqual(machine.state(), 4 if reset else 0)
            self.assertEqual(self.rig(machine.snapshot()).found(), b'N'*16)

    def test_compaction_preserves_all_latest_records_and_publishes_before_source_erase(self):
        for source, destination in ((A, B), (B, A)):
            original = [record(bytes([i%4])*8, bytes([i])*16) for i in range(163)]
            machine = self.rig({source: page(original)})
            machine.submit(b'N'*16)
            seen_retirement = []
            def inspect(current):
                if source in current.page_parts:
                    self.assertEqual(current.uc.mem_read(current.address('air_pairing_store_page'), 1)[0], int(destination == B))
                    self.assertEqual(bytes(current.uc.mem_read(destination, 125)), b''.join(original[159:])+record(key=b'N'*16))
                    seen_retirement.append(1)
            machine.finish(inspect)
            self.assertEqual(machine.call('cat_keys_error'), 0)
            self.assertTrue(seen_retirement)
            self.assertEqual(machine.page_parts, {destination: 85, source: 85})
            self.assertEqual(bytes(machine.uc.mem_read(source, 4096)), BLANK)
            reboot = self.rig(machine.snapshot())
            self.assertEqual(reboot.found(), b'N'*16)
            for old in original[159:]: self.assertEqual(reboot.found(old[1:9]), old[9:])

    def test_power_cut_across_compaction_never_selects_partly_copied_keys(self):
        original = [record(DEVICE if i%3 == 0 else bytes([i%3])*8, bytes([i])*16) for i in range(163)]
        machine = self.rig({A: page(original)}); machine.submit(b'N'*16)
        snapshots = {}
        def inspect(current):
            snapshot = current.snapshot()
            fingerprint = tuple(snapshot.values())
            snapshots[fingerprint] = snapshot
        inspect(machine); machine.finish(inspect)
        self.assertGreater(len(snapshots), 35)
        for cut, snapshot in enumerate(snapshots.values()):
            with self.subTest(cut=cut):
                reboot = self.rig(snapshot)
                self.assertEqual(reboot.state(), 0)
                self.assertIn(reboot.found(), (original[162][9:], b'N'*16))
                self.assertEqual(reboot.found(bytes([1])*8), original[160][9:])
                self.assertEqual(reboot.found(bytes([2])*8), original[161][9:])

    def test_full_unique_page_fails_without_dropping_an_old_identity(self):
        original = [record(i.to_bytes(8, 'little'), bytes([i])*16) for i in range(163)]
        machine = self.rig({A: page(original)}); before = machine.snapshot()
        machine.submit(b'N'*16); machine.finish()
        self.assertEqual(machine.call('cat_keys_error'), 3)
        self.assertEqual(machine.snapshot(), before)
        self.assertFalse(machine.writes)
        # Replacing an existing key needs no additional identity slot.
        replaced = self.rig({A: page(original)})
        replaced.submit(b'N'*16, identity=(162).to_bytes(8, 'little')); replaced.finish()
        self.assertEqual(replaced.call('cat_keys_error'), 0)
        self.assertEqual(self.rig(replaced.snapshot()).found((162).to_bytes(8, 'little')), b'N'*16)

    def test_clear_both_pages_uses_partial_erase_and_waits_for_durable_done(self):
        machine = self.rig({A: page([record()]), B: page([record(b'device02')])})
        machine.write('air_host_running', 1, size=1)
        self.assertTrue(machine.call('cat_keys_clear', instruction_limit=3000000))
        self.assertEqual(machine.page_parts, {A: 85, B: 85})
        self.assertEqual(machine.state(), 0)
        self.assertEqual(bytes(machine.uc.mem_read(A, 8192)), BLANK*2)
        self.assertEqual(machine.uc.mem_read(machine.address('air_host_running'), 1), b'\1')
        self.assertEqual(machine.call('cat_journal_pending_target'), 0)
        before = machine.writes[:]
        self.assertTrue(machine.call('cat_keys_clear'))
        self.assertEqual(machine.writes, before)

    def test_conflict_voltage_clock_and_timeout_fail_closed(self):
        conflict = self.rig(); conflict.submit(b'K'*16)
        self.assertFalse(conflict.submit(b'Q'*16, b'device02'))
        self.assertEqual(conflict.call('cat_keys_error'), 2)
        for reason in ('clock', 'voltage', 'timeout'):
            machine = self.rig(); machine.submit(b'N'*16); machine.step()
            if reason == 'clock': machine.write('test_clock_lost', 1)
            elif reason == 'voltage': machine.put(0x40000108, 1)
            else: machine.write('test_tick', 6002)
            machine.finish()
            self.assertEqual(machine.state(), 5)
            self.assertEqual(machine.call('cat_keys_error'), {'clock':7, 'voltage':4, 'timeout':6}[reason])
            self.assertEqual(bytes(machine.uc.mem_read(A, 4096)), BLANK)

    def test_timeout_after_flash_job_started_releases_worker_but_keeps_recovery_intent(self):
        original = [record(key=bytes([i])*16) for i in range(163)]
        machine = self.rig({A: page(original)})
        machine.submit(b'N'*16)
        for _ in range(40):
            machine.step()
            if machine.parts: break
        self.assertGreater(machine.parts, 0)
        self.assertEqual(machine.call('cat_flash_status'), 1)
        machine.write('test_tick', 7000); machine.step()
        self.assertEqual(machine.call('cat_keys_error'), 6)
        self.assertEqual(machine.call('cat_flash_status'), 0)
        self.assertEqual(machine.state(), 5)
        reboot = self.rig(machine.snapshot())
        self.assertEqual(reboot.state(), 0)
        self.assertEqual(reboot.found(), bytes([162])*16)
