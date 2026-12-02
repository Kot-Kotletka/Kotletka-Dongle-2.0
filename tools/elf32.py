"""Small read-only ELF32/ARM inspector for build gates and offline boot tests."""
from dataclasses import dataclass
from pathlib import Path
import struct


@dataclass(frozen=True)
class Section:
    name: str
    kind: int
    flags: int
    address: int
    offset: int
    size: int
    link: int
    info: int
    entry_size: int


@dataclass(frozen=True)
class Symbol:
    name: str
    value: int
    size: int
    info: int
    section: int


class Elf32:
    def __init__(self, path):
        self.path = Path(path)
        self.data = self.path.read_bytes()
        if self.data[:7] != b'\x7fELF\x01\x01\x01':
            raise ValueError('Expected ELF32 little-endian version 1')
        h = struct.unpack_from('<HHIIIIIHHHHHH', self.data, 16)
        self.kind, machine, _, self.entry, phoff, shoff = h[:6]
        if machine != 40 or h[10] != 40 or h[12] >= h[11]:
            raise ValueError('Unsupported ELF header or non-ARM object')
        raw = [struct.unpack_from('<10I', self.data, shoff + i * 40) for i in range(h[11])]
        names = raw[h[12]]
        name_data = self.data[names[4]:names[4] + names[5]]
        self.sections = [Section(self.string(name_data, s[0]), s[1], s[2], s[3], s[4],
                                 s[5], s[6], s[7], s[9]) for s in raw]
        self.symbols = {}
        self.symbol_tables = {}
        for number, s in enumerate(self.sections):
            if s.kind != 2:
                continue
            if s.entry_size != 16:
                raise ValueError('Unsupported symbol entry size')
            strings = self.section_data(s.link)
            table = []
            for offset in range(s.offset, s.offset + s.size, 16):
                name, value, size, info, _, section = struct.unpack_from('<IIIBBH', self.data, offset)
                name = self.string(strings, name)
                symbol = Symbol(name, value, size, info, section)
                table.append(symbol)
                if name:
                    self.symbols[name] = symbol
            self.symbol_tables[number] = table
        self.loads = []
        if h[9] and h[8] != 32:
            raise ValueError('Unsupported program header size')
        for i in range(h[9]):
            kind, offset, virtual, physical, filesz, memsz, flags, align = struct.unpack_from(
                '<8I', self.data, phoff + i * 32)
            if kind == 1:
                self.loads.append((virtual, physical, self.data[offset:offset + filesz], memsz))

    @staticmethod
    def string(data, offset):
        end = data.index(0, offset)
        return data[offset:end].decode('utf-8')

    def section_data(self, index):
        s = self.sections[index]
        return bytes(s.size) if s.kind == 8 else self.data[s.offset:s.offset + s.size]

    def symbol_bytes(self, name):
        sym = self.symbols[name]
        if not 0 < sym.section < len(self.sections):
            raise ValueError(f'{name} has no owned section')
        section = self.sections[sym.section]
        start = sym.value - section.address
        return self.section_data(sym.section)[start:start + sym.size]

    def pointer_target(self, name, offset=0):
        """Resolve one R_ARM_ABS32 data pointer in a relocatable object.

        Return target symbol and addend. Undefined targets remain explicit; they
        are not silently mapped to stock addresses or filled with zero stubs.
        """
        symbol = self.symbols[name]
        for relocation in self.sections:
            if relocation.kind != 9 or relocation.info != symbol.section:
                continue
            if relocation.entry_size != 8:
                raise ValueError('Unsupported ELF relocation entry')
            for pos in range(relocation.offset, relocation.offset + relocation.size, 8):
                address, info = struct.unpack_from('<II', self.data, pos)
                if address != symbol.value + offset:
                    continue
                if info & 255 != 2:
                    raise ValueError('Expected R_ARM_ABS32 data relocation')
                target = self.symbol_tables[relocation.link][info >> 8]
                addend = struct.unpack_from('<I', self.section_data(symbol.section), address)[0]
                return target, addend
        raise ValueError(f'No pointer relocation at {name}+{offset}')

    def pointed_bytes(self, name, offset, size):
        target, addend = self.pointer_target(name, offset)
        if not 0 < target.section < len(self.sections):
            raise ValueError('Pointer target is not defined in this object')
        start = target.value + addend - self.sections[target.section].address
        return self.section_data(target.section)[start:start + size]
