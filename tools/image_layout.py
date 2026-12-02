"""Image layout and UF2 functions from the original CAT build tools."""
import struct
from build_device_objects import REQUIRED_IRQS

APP_START = 0x26000
APP_LIMIT = 0x53000  # Legacy settings, WCF2, journal and all higher flash protected.
RAM_START = 0x2001b000
STACK_TOP = 0x2003fff8


def application_bytes(elf):
    """Validate an owned executable, then flatten only its flash load bytes."""
    if elf.kind != 2:
        raise ValueError('Expected an executable, not a relocatable/test object')
    for symbol in elf.symbols.values():
        if symbol.section == 0 and symbol.info >> 4 == 1:
            raise ValueError('Unresolved symbol: ' + symbol.name)
    if any('stub' in section.name for section in elf.sections):
        raise ValueError('Oracle stub section in application')
    default = elf.symbols['Default_Handler'].value
    for name in REQUIRED_IRQS:
        symbol = elf.symbols[name]
        if symbol.info >> 4 != 1 or symbol.value == default:
            raise ValueError('Missing active handler: ' + name)
    if not RAM_START <= elf.symbols['__bss_end__'].value <= elf.symbols['__StackLimit'].value < STACK_TOP:
        raise ValueError('Invalid application RAM/stack layout')
    segments = sorted((physical, data) for virtual, physical, data, size in elf.loads if data)
    if not segments or segments[0][0] != APP_START:
        raise ValueError('Missing application vector prefix')
    end = APP_START
    for physical, data in segments:
        if physical < end or physical + len(data) > APP_LIMIT:
            raise ValueError('Overlapping load bytes or protected flash range')
        end = physical + len(data)
    result = bytearray(b'\xff' * (end - APP_START))
    for address, data in segments:
        result[address - APP_START:address - APP_START + len(data)] = data
    sp, reset = struct.unpack_from('<II', result)
    if sp != STACK_TOP or reset != elf.entry or reset != elf.symbols['Reset_Handler'].value:
        raise ValueError('Invalid initial SP or reset entry')
    if not reset & 1 or not APP_START <= (reset & ~1) < end:
        raise ValueError('Reset handler outside application or not Thumb')
    ram_start = elf.symbols['__ramfunc_start__'].value
    ram_end = elf.symbols['__ramfunc_end__'].value
    ram_loads = [(virtual, data) for virtual, physical, data, size in elf.loads
                 if data and RAM_START <= virtual < STACK_TOP]
    if not any(virtual <= ram_start <= ram_end <= virtual + len(data) for virtual, data in ram_loads):
        raise ValueError('RAM functions have no owned flash initializer')
    for pointer in struct.unpack_from('<63I', result, 4):
        address = pointer & ~1
        owned_code = APP_START <= address < end or ram_start <= address < ram_end
        if pointer and (not pointer & 1 or not owned_code):
            raise ValueError('Vector outside the owned flash/RAM application code')
    if len(result) % 4:
        result += b'\xff' * (4 - len(result) % 4)
    return bytes(result)


def nano_uf2(raw):
    # Standard nice!nano/nRF52840 UF2 (S140 6.1.1). Keep all 256-byte blocks
    # strictly within the application. No bootloader, SoftDevice or settings.
    padded = raw + b'\xff'*(-len(raw)%256)
    if not raw or APP_START+len(padded)>APP_LIMIT: raise ValueError('Invalid UF2 application range')
    n = len(padded)//256
    return b''.join(struct.pack('<8I',0x0a324655,0x9e5d5157,0x2000,APP_START+i*256,256,i,n,0xada52840)
                    + padded[i*256:(i+1)*256] + bytes(220) + struct.pack('<I',0x0ab16f30) for i in range(n))


