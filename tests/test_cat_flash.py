"""Execute the actual RAM NVMC worker against explicit peripheral models.

No physical flash and no cycle-accurate claim. Check scheduling decisions and
register/mask ordering, not actual ISR latency, RF loss or silicon erase time.
"""
import struct
import unittest
from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_PRIMASK, UC_ARM_REG_IPSR, UC_ARM_REG_BASEPRI, UC_ARM_REG_FAULTMASK, UC_ARM_REG_CONTROL

import probe
from native_elf import NativeArm

TIMER, NVMC, PPI = 0x4001a000, 0x4001e000, 0x4001f000
PAGE, REQUEST = 0xd9000, 0x20001000
PROGRAM, ERASE = 1, 2
IDLE, BUSY, DONE, ERROR = range(4)


class FlashRig(NativeArm):
    def __init__(self, elf, keep_it_state=True):
        super().__init__(elf, keep_it_state=keep_it_state)
        self.uc.mem_map(0x40000000, 0x30000)
        self.uc.mem_map(0x53000, 0x6000)
        self.uc.mem_map(0xd9000, 0x2000)
        self.uc.mem_write(0x53000, b'\xff'*0x6000)
        self.uc.mem_write(PAGE, b'\x5a'*4096)
        self.now = 0
        self.busy = 0
        self.hang = False
        self.parts = 0
        self.complete_parts = 85
        self.writes = []
        self.ready_masks = []
        self.bad_busy_fetches = []
        self.reset = False
        self.pof_race = False
        self.tick_race = False
        self.halt_delay = 0
        self.restart_from_tick = False
        self.stop_during_wait = False
        self.deferred = {}
        for address, value in {
            TIMER+0x504: 0, TIMER+0x508: 0, TIMER+0x510: 4, TIMER+0x200: 1,
            TIMER+0x540: 1500, TIMER+0x304: 1 << 16, 0xe000e100: 1 << 26,
            NVMC+0x400: 1, 0x4000040c: 0x10001, 0x40000510: 0x39,
        }.items(): self.put(address, value)
        self.uc.hook_add(UC_HOOK_MEM_WRITE, self.write_hook)
        self.uc.hook_add(UC_HOOK_MEM_READ, self.read_hook, begin=NVMC+0x400, end=NVMC+0x403)
        self.uc.hook_add(UC_HOOK_CODE, self.code_hook)

    def put(self, address, value): self.uc.mem_write(address, struct.pack('<I', value))
    def word(self, address): return int.from_bytes(self.uc.mem_read(address, 4), 'little')

    def write_hook(self, uc, access, address, size, value, user):
        if address >= 0x40000000 or 0x53000 <= address < 0x59000 or PAGE <= address < PAGE+0x2000:
            self.writes.append((address, value, uc.reg_read(UC_ARM_REG_PRIMASK)))
        if address == TIMER+0x44:
            self.put(TIMER+0x544, self.now)
            if self.tick_race: self.put(TIMER+0x140, 1)
        elif address == self.address('test_halts'):
            self.now += self.halt_delay
        elif address == 0x40000510 and not value & 1 and self.pof_race:
            self.put(0x40000108, 1)
        elif address == NVMC+0x518:
            assert value in (0x54000, 0x55000, 0x57000, 0x58000, PAGE, PAGE+4096)
            assert self.word(NVMC+0x504) == 2
            assert self.word(NVMC+0x51c) == 1
            assert self.word(0x40000510) & 1 == 0
            self.parts += 1
            if self.uc.mem_read(self.address('air_host_running'), 1) == b'\1':
                assert self.uc.mem_read(self.address('m_nrf_esb_mainstate'), 1) == b'\0'
            if self.parts >= self.complete_parts: uc.mem_write(value, b'\xff'*4096)
            self.busy = 3
        elif 0x53000 <= address < 0x59000 or PAGE <= address < PAGE+0x2000:
            assert self.word(NVMC+0x504) == 1
            assert self.word(0x40000510) & 1 == 0
            self.deferred[address] = self.word(address) & value
            self.busy = 3
        elif address == 0xe000ed0c and value & 4:
            self.reset = True
            uc.emu_stop()

    def read_hook(self, uc, access, address, size, value, user):
        if self.busy:
            self.ready_masks.append(uc.reg_read(UC_ARM_REG_PRIMASK))
            self.put(NVMC+0x400, 0)
            if not self.hang: self.busy -= 1
        else:
            # Initial tests may deliberately set READY to 0 before starting.
            if self.ready_masks: self.put(NVMC+0x400, 1)
            if self.ready_masks and self.restart_from_tick:
                self.uc.mem_write(self.address('m_nrf_esb_mainstate'), b'\1')
            if self.ready_masks and self.stop_during_wait:
                self.uc.mem_write(self.address('air_host_running'), b'\0')

    def code_hook(self, uc, address, size, user):
        for destination, value in self.deferred.items(): self.put(destination, value)
        self.deferred.clear()
        if self.busy and not 0x20000000 <= address < 0x20040000:
            self.bad_busy_fetches.append(address)

    def start(self, kind=ERASE, address=PAGE, value=0):
        self.uc.mem_write(REQUEST, struct.pack('<3I', kind, address, value))
        return self.call('cat_flash_start', REQUEST)

    def service(self): self.call('cat_flash_service', instruction_limit=1000000)
    def status(self): return self.call('cat_flash_status')


class CatFlash(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.elf = probe.link('cat_flash', 'cat_flash_probe.ld', (
            'firmware/cat_config.c', 'firmware/cat_journal.c', 'firmware/cat_flash.c',
            'tests/fixtures/cat_flash_probe.c'))

    def rig(self): return FlashRig(self.elf)

    @staticmethod
    def tick(machine, tick, outcome, service=True):
        """One hardware tick, looked at near its start and late (900 us).
        'ack': the stock ACK counter moves between the two looks; 'late': it
        moves after the last look, so it cannot be placed in a tick; None: no
        ACK. A chunk started at the first look halts RX over the exchange, so
        that tick then has no ACK. Returns the erase chunks started."""
        machine.write('test_tick', tick)
        look = machine.service if service else (lambda: machine.call('cat_flash_observe'))
        before = machine.parts
        machine.now = 10; look()
        if machine.parts != before: outcome = None
        acks = machine.address('m_count_rx_events')
        if outcome == 'ack': machine.put(acks, machine.word(acks)+1)
        machine.now = 900; look()
        if outcome == 'late': machine.put(acks, machine.word(acks)+1)
        return machine.parts - before

    def linked(self):
        """Host running in PRX with four ticks that each ended with an ACK."""
        machine = self.rig()
        machine.write('air_host_running', 1, size=1)
        machine.write('m_nrf_esb_mainstate', 1, size=1)
        for tick in range(4): self.tick(machine, tick, 'ack', service=False)
        return machine

    def test_linked_erase_leaves_a_free_tick_and_follows_a_tick_with_an_ack(self):
        machine = self.linked(); self.assertTrue(machine.start())
        chunks = [t for t in range(4, 400) if self.tick(machine, t, 'ack')]
        self.assertEqual(machine.status(), DONE)
        self.assertEqual(chunks, list(range(4, 174, 2)))
        self.assertFalse(machine.bad_busy_fetches)

    def test_chunk_waits_for_a_good_previous_tick_at_most_eight_ticks(self):
        machine = self.linked(); self.assertTrue(machine.start())
        outcome = lambda t: 'ack' if t < 6 or t >= 40 else 'late'
        chunks = [t for t in range(4, 50) if self.tick(machine, t, outcome(t))]
        self.assertEqual(chunks, [4, 6, 14, 22, 30, 38, 41, 43, 45, 47, 49])

    def test_without_acks_the_original_back_to_back_schedule_is_kept(self):
        machine = self.rig()
        machine.write('air_host_running', 1, size=1)
        machine.write('m_nrf_esb_mainstate', 1, size=1)
        self.assertTrue(machine.start())
        self.assertEqual([t for t in range(100) if self.tick(machine, t, None)], list(range(85)))
        silent = self.linked(); self.assertTrue(silent.start())
        chunks = [t for t in range(4, 60) if self.tick(silent, t, None)]
        self.assertEqual(chunks[:2], [4, 12], 'link still counted active: spaced, bounded')
        self.assertEqual(chunks[2:5], [19, 20, 21], 'idle 16 ticks after the last ACK (tick 3)')

    def test_linked_word_waits_for_this_ticks_ack_and_costs_no_tick(self):
        machine = self.linked(); machine.put(PAGE, 0xffffffff)
        machine.write('test_tick', 4); machine.now = 10
        self.assertTrue(machine.start(PROGRAM, PAGE, 0x12345678)); machine.service()
        self.assertEqual(machine.word(PAGE), 0xffffffff, 'never before the exchange of this tick')
        self.assertEqual(machine.word(machine.address('test_halts')), 0)
        acks = machine.address('m_count_repeats'); machine.put(acks, machine.word(acks)+1)
        machine.now = 900; machine.service()
        self.assertEqual(machine.word(PAGE), 0x12345678)
        self.assertEqual(machine.status(), DONE)
        self.assertEqual(machine.word(machine.address('test_halts')), 1)
        machine.call('cat_flash_release')
        self.assertTrue(machine.start())
        self.assertEqual(self.tick(machine, 5, 'ack'), 1, 'tick 4 kept its exchange')

    def test_linked_word_without_a_placed_ack_is_bounded_then_spaced(self):
        machine = self.linked(); machine.put(PAGE, 0xffffffff)
        machine.write('test_tick', 4)
        self.assertTrue(machine.start(PROGRAM, PAGE, 0x12345678))
        for t in range(4, 12):
            self.tick(machine, t, 'late')
            if machine.status() == DONE: break
        self.assertEqual(t, 8)
        machine.call('cat_flash_release'); self.assertTrue(machine.start())
        self.assertEqual([t for t in range(9, 12) if self.tick(machine, t, 'ack')], [10],
                         'a word which may have cut tick 8 leaves tick 9 untouched')

    def test_cycle_never_runs_in_a_later_tick_than_decided(self):
        machine = self.rig(); self.assertTrue(machine.start())
        entry = machine.address('cat_flash_cycle') & ~1
        def next_tick(uc, address, size, user):
            machine.put(machine.address('test_tick'), machine.word(machine.address('test_tick'))+1)
        handle = machine.uc.hook_add(UC_HOOK_CODE, next_tick, begin=entry, end=entry)
        machine.service()
        self.assertEqual(machine.parts, 0)
        self.assertEqual(machine.status(), BUSY)
        machine.uc.hook_del(handle); machine.service()
        self.assertEqual(machine.parts, 1)

    def test_exactly_85_one_ms_chunks_and_restore_nvmc_and_pof(self):
        machine = self.rig()
        machine.complete_parts = 1 # An early all-ones read does not prove complete erasure.
        self.assertTrue(machine.start())
        self.assertFalse(machine.start())
        for part in range(85):
            machine.service()
            self.assertEqual(machine.parts, part+1)
            self.assertEqual(machine.status(), DONE if part == 84 else BUSY)
            self.assertEqual(machine.word(NVMC+0x504), 0)
            self.assertEqual(machine.word(0x40000510), 0x39)
        self.assertEqual(machine.parts, 85)
        self.assertFalse(machine.bad_busy_fetches)
        self.assertTrue(machine.ready_masks)
        self.assertEqual(set(machine.ready_masks), {0})
        self.assertNotIn(NVMC+0x508, [a for a, _, _ in machine.writes])
        self.assertFalse(machine.start())
        machine.call('cat_flash_release')
        self.assertEqual(machine.status(), IDLE)

    def test_deadline_for_all_sof_periods_and_pending_tick_race(self):
        for period in (1499, 1500, 1501):
            for now in (0, period-1150, period-1149, period-1, period, 0xffff):
                machine = self.rig(); machine.put(TIMER+0x540, period); machine.now = now
                self.assertTrue(machine.start()); machine.service()
                self.assertEqual(machine.parts, int(now <= period-1150), (period, now))
        for pending in ('before', 'during_capture'):
            machine = self.rig(); machine.start()
            if pending == 'before': machine.put(TIMER+0x140, 1)
            else: machine.tick_race = True
            machine.service()
            self.assertEqual(machine.parts, 0)
            self.assertEqual(machine.status(), BUSY)

    def test_reject_wrong_layout_alignment_and_timer_ownership(self):
        for address in (0, 0x26000, 0x53000, 0x56000, 0xd8000, 0xe0000, PAGE+1, PAGE+4):
            machine = self.rig()
            self.assertFalse(machine.start(address=address))
            self.assertFalse(machine.writes)
        for register, value in ((TIMER+0x504, 1), (TIMER+0x508, 3), (TIMER+0x510, 0),
                                (TIMER+0x540, 1000), (TIMER+0x200, 0),
                                (TIMER+0x304, 0), (TIMER+0x304, 3 << 16)):
            machine = self.rig(); machine.put(register, value)
            self.assertFalse(machine.start())
        for channel in (0, 3, 19):
            for offset, task in ((0x510+8*channel, TIMER+0x144),
                                 (0x514+8*channel, TIMER+0x44),
                                 (0x910+4*channel, TIMER+0x44)):
                machine = self.rig(); machine.put(PPI+0x500, 1 << channel); machine.put(PPI+offset, task)
                self.assertFalse(machine.start())
        for channel in (20, 27, 31):
            machine = self.rig(); machine.put(PPI+0x500, 1 << channel)
            machine.put(PPI+0x910+4*channel, TIMER+0x44)
            self.assertFalse(machine.start())

    def test_wait_for_a_radio_window_has_a_hardware_tick_deadline_and_safe_abort(self):
        machine = self.rig(); machine.now = 1400
        self.assertTrue(machine.start()); machine.service()
        self.assertEqual(machine.parts, 0)
        machine.write('test_tick', 6001); machine.service()
        self.assertEqual(machine.status(), ERROR)
        self.assertEqual(machine.call('cat_flash_last_error'), 6)
        machine.call('cat_flash_release')
        self.assertTrue(machine.start()); machine.put(NVMC+0x400, 0)
        self.assertFalse(machine.call('cat_flash_abort'))
        self.assertEqual(machine.status(), BUSY)
        machine.put(NVMC+0x400, 1)
        self.assertTrue(machine.call('cat_flash_abort'))
        self.assertEqual(machine.call('cat_flash_last_error'), 7)
        machine.call('cat_flash_release')
        self.assertEqual(machine.status(), IDLE)
        self.assertEqual(machine.call('cat_flash_last_error'), 7, 'FLASH-CAUSE-001: survives release')

    def test_lost_tick_counter_refuses_runtime_work_but_boot_recovery_needs_no_clock(self):
        machine = self.rig(); machine.write('test_clock_lost', 1)
        self.assertFalse(machine.start())
        machine.write('test_clock_lost', 0); machine.start()
        machine.write('test_clock_lost', 1); machine.service()
        self.assertEqual(machine.status(), ERROR)
        self.assertEqual(machine.parts, 0)

    def test_not_started_on_internal_clock_busy_nvmc_or_foreign_config(self):
        for register, value in ((0x4000040c, 0x10000), (0x4000040c, 1),
                                (NVMC+0x400, 0), (NVMC+0x504, 1), (NVMC+0x504, 2)):
            machine = self.rig(); machine.put(register, value); machine.start(); machine.service()
            self.assertEqual(machine.parts, 0)
            self.assertEqual(machine.status(), BUSY)
            self.assertFalse([a for a, _, _ in machine.writes if NVMC <= a < NVMC+4096])

    def test_errata242_power_warning_and_race_never_start_nvmc(self):
        for race in (False, True):
            machine = self.rig(); machine.start()
            if race: machine.pof_race = True
            else: machine.put(0x40000108, 1)
            machine.service()
            self.assertEqual(machine.status(), ERROR)
            self.assertEqual(machine.call('cat_flash_last_error'), 4)
            self.assertEqual(machine.parts, 0)
            self.assertEqual(machine.word(0x40000510), 0x39)
            self.assertFalse([a for a, _, _ in machine.writes if NVMC <= a < NVMC+4096])

    def test_softdevice_is_not_bypassed_at_start_or_during_job(self):
        machine = self.rig(); machine.write('test_softdevice_enabled', 1)
        self.assertFalse(machine.start())
        machine.write('test_softdevice_enabled', 0); self.assertTrue(machine.start())
        machine.write('test_softdevice_enabled', 1); machine.service()
        self.assertEqual(machine.status(), ERROR)
        self.assertEqual(machine.parts, 0)
        self.assertFalse(machine.writes)

    def test_boot_recovery_requires_radio_usb_and_timer_to_remain_uninitialized(self):
        machine = self.rig()
        machine.put(TIMER+0x304, 0); machine.put(0xe000e100, 0)
        machine.uc.mem_write(REQUEST, struct.pack('<3I', ERASE, PAGE, 0))
        self.assertTrue(machine.call('cat_flash_start_boot', REQUEST))
        machine.service()
        self.assertEqual(machine.parts, 1)
        self.assertNotIn(TIMER+0x44, [a for a, _, _ in machine.writes])
        machine.put(0x40027500, 1)
        machine.service()
        self.assertEqual(machine.status(), ERROR)
        self.assertEqual(machine.parts, 1)
        for register, value in ((0x40027500, 1), (0x40001550, 3),
                                (TIMER+0x304, 1 << 16), (0xe000e100, 1 << 1)):
            candidate = self.rig(); candidate.put(TIMER+0x304, 0); candidate.put(0xe000e100, 0)
            candidate.put(register, value)
            candidate.uc.mem_write(REQUEST, struct.pack('<3I', ERASE, PAGE, 0))
            self.assertFalse(candidate.call('cat_flash_start_boot', REQUEST))

    def test_masked_or_interrupt_context_is_rejected_without_unmasking(self):
        for register, value in ((UC_ARM_REG_PRIMASK, 1), (UC_ARM_REG_IPSR, 16),
                                (UC_ARM_REG_BASEPRI, 0x60), (UC_ARM_REG_FAULTMASK, 1),
                                (UC_ARM_REG_CONTROL, 1)):
            machine = self.rig()
            machine.uc.reg_write(register, value)
            machine.clean_cpu = machine.uc.context_save()
            self.assertFalse(machine.start())
            self.assertFalse(machine.writes)
            self.assertEqual(machine.uc.reg_read(register), value)

    def test_temporary_tick_irq_mask_for_pairing_ack_defers_without_failing_job(self):
        machine = self.rig(); self.assertTrue(machine.start())
        machine.put(0xe000e100, 0)
        machine.service()
        self.assertEqual(machine.status(), BUSY)
        self.assertEqual(machine.parts, 0)
        machine.put(0xe000e100, 1 << 26)
        machine.service()
        self.assertEqual(machine.parts, 1)

    def test_radio_is_quiet_for_flash_but_an_inflight_ack_is_not_cut(self):
        machine = self.rig()
        machine.write('air_host_running', 1, size=1)
        machine.write('m_nrf_esb_mainstate', 2, size=1)
        self.assertTrue(machine.start()); machine.service()
        self.assertEqual(machine.parts, 0)
        self.assertEqual(machine.word(machine.address('test_halts')), 0)
        machine.write('m_nrf_esb_mainstate', 1, size=1)
        machine.service()
        self.assertEqual(machine.parts, 1)
        self.assertEqual(machine.word(machine.address('test_halts')), 1)
        self.assertEqual(machine.word(machine.address('test_starts')), 1)
        self.assertEqual(machine.uc.mem_read(machine.address('m_nrf_esb_mainstate'), 1), b'\1')
        self.assertEqual(set(machine.ready_masks), {0})

    def test_hardware_tx_state_also_defers_when_software_state_lags(self):
        for state in (9, 10, 11, 12):
            machine = self.rig()
            machine.write('air_host_running', 1, size=1)
            machine.write('m_nrf_esb_mainstate', 1, size=1)
            machine.put(0x40001550, state)
            machine.start(); machine.service()
            self.assertEqual(machine.parts, 0)
            self.assertEqual(machine.word(machine.address('test_halts')), 0)

    def test_late_halt_rechecks_deadline_and_restores_radio_without_erasing(self):
        machine = self.rig(); machine.now = 340; machine.halt_delay = 20
        machine.write('air_host_running', 1, size=1)
        machine.write('m_nrf_esb_mainstate', 1, size=1)
        machine.start(); machine.service()
        self.assertEqual(machine.parts, 0)
        self.assertEqual(machine.word(machine.address('test_halts')), 1)
        self.assertEqual(machine.word(machine.address('test_starts')), 1)

    def test_do_not_restart_twice_or_undo_a_radio_stop_during_flash(self):
        for restart in (False, True):
            machine = self.rig()
            machine.write('air_host_running', 1, size=1)
            machine.write('m_nrf_esb_mainstate', 1, size=1)
            machine.restart_from_tick = restart; machine.stop_during_wait = not restart
            machine.start(); machine.service()
            self.assertEqual(machine.parts, 1)
            self.assertEqual(machine.word(machine.address('test_starts')), 0)

    def test_word_program_is_and_mask_verified_and_noop_does_not_wear_flash(self):
        machine = self.rig()
        machine.put(PAGE, 0xff00ffff)
        self.assertTrue(machine.start(PROGRAM, PAGE, 0xffff1234)); machine.service()
        self.assertEqual(machine.word(PAGE), 0xff001234)
        self.assertEqual(machine.status(), DONE)
        self.assertEqual(machine.word(NVMC+0x504), 0)
        self.assertEqual(set(machine.ready_masks), {0})
        self.assertFalse(machine.bad_busy_fetches)
        machine.call('cat_flash_release'); machine.writes.clear()
        self.assertTrue(machine.start(PROGRAM, PAGE, 0xffffffff)); machine.service()
        self.assertEqual(machine.status(), DONE)
        self.assertFalse(machine.writes)

    def test_unicorn_workaround_is_required_for_conditional_flash_store(self):
        broken = FlashRig(self.elf, keep_it_state=False)
        broken.put(PAGE, 0xff00ffff)
        self.assertTrue(broken.start(PROGRAM, PAGE, 0xffff1234))
        broken.service()
        self.assertTrue(broken.bad_busy_fetches, 'Recheck workaround when emulator changes')
        self.assertEqual(broken.ready_masks, [], 'Old emulator skips the real READY loop')

    def test_incomplete_page_is_never_reported_successful(self):
        machine = self.rig(); machine.complete_parts = 86; machine.start()
        for _ in range(85): machine.service()
        self.assertEqual(machine.status(), ERROR)
        self.assertEqual(machine.call('cat_flash_last_error'), 5)

    def test_stuck_ready_requests_reset_from_ram_instead_of_spinning_forever(self):
        machine = self.rig(); machine.start(); machine.hang = True
        with self.assertRaisesRegex(AssertionError, 'did not return'): machine.service()
        self.assertTrue(machine.reset)
        self.assertFalse(machine.bad_busy_fetches)
        self.assertEqual(set(machine.ready_masks), {0})
