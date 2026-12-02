"""Execute source-built TEST_ONLY ARM ELFs without loading the stock binary."""
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_XPSR


class NativeArm:
    def __init__(self, elf, keep_it_state=True):
        self.elf = elf
        self.uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        self.uc.mem_map(0x100000, 0x40000)
        if any(0 <= virtual < 0x100000 for virtual, _, _, _ in elf.loads):
            # A source-linked DEVELOPMENT_ONLY ELF is also tested offline.
            # This maps simulated flash; it does not load the reference image.
            self.uc.mem_map(0, 0x100000)
        self.uc.mem_map(0x200000, 0x1000)
        self.uc.mem_map(0x20000000, 0x40000)
        self.uc.mem_map(0xe000e000, 0x1000)
        if 'cat_trace_tick' in elf.symbols:
            self.uc.mem_map(0xe0001000, 0x1000) # DWT registers, not a simulated cycle clock.
        for virtual, physical, data, memsz in elf.loads:
            if data:
                self.uc.mem_write(virtual, data)
        if keep_it_state:
            # Same Unicorn 2.1.4 workaround as recovered_lib.Machine. Native
            # peripheral models also hook conditional Thumb stores, including
            # the NVMC trigger. Never let stale IT state skip the READY wait.
            self.uc.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, self._keep_it_state)
        self.clean_cpu = self.uc.context_save()

    @staticmethod
    def _keep_it_state(uc, access, address, size, value, user):
        xpsr = uc.reg_read(UC_ARM_REG_XPSR)
        if xpsr & 0x0600fc00:
            uc.reg_write(UC_ARM_REG_XPSR, xpsr & ~0x0600fc00)

    def address(self, name):
        return self.elf.symbols[name].value

    def call(self, name, *args, instruction_limit=300000):
        self.uc.context_restore(self.clean_cpu)
        for reg, value in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), (*args, 0, 0, 0, 0)):
            self.uc.reg_write(reg, value)
        self.uc.reg_write(UC_ARM_REG_SP, 0x2003f000)
        self.uc.reg_write(UC_ARM_REG_LR, 0x200001)
        self.uc.emu_start(self.address(name) | 1, 0x200000, count=instruction_limit)
        if self.uc.reg_read(UC_ARM_REG_PC) != 0x200000:
            raise AssertionError(f'{name} did not return')
        return self.uc.reg_read(UC_ARM_REG_R0)

    def write(self, name, value, size=4):
        self.uc.mem_write(self.address(name), value.to_bytes(size, 'little'))
