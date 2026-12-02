"""Source-link a development ELF. Never package or flash an unqualified image.

The executable is for source integration/boot-emulator testing. It is not a
release: hardware and complete application qualification are gates
separate from a successful link. No original image enters this build.
"""
import json
import build_device_objects as cc
from elf32 import Elf32


def link():
    ROOT, OUT = cc.ROOT, cc.OUT
    compiler = str(cc.TOOLS / 'arm-none-eabi-gcc.exe')
    output = OUT / 'DEVELOPMENT_ONLY_application.elf'
    cc.checked_run([compiler, '-mcpu=cortex-m4', '-mthumb', '-mfloat-abi=soft', '-nostdlib',
                 '-Wl,--gc-sections,--no-warn-rwx-segments',
                 '-Wl,-T,' + str(ROOT / 'firmware/application.ld'),
                 '-Wl,-Map,' + str(OUT / 'DEVELOPMENT_ONLY_application.map'),
                 str(OUT / 'application_unresolved.o'), '-Wl,--start-group', '-lc', '-lgcc',
                 '-Wl,--end-group', '-o', str(output)])
    elf = Elf32(output)
    undefined = [s.name for s in elf.symbols.values() if s.section == 0 and s.info >> 4 == 1]
    if undefined:
        raise RuntimeError('Undefined symbols in executable: ' + ', '.join(undefined))
    for virtual, physical, contents, memsize in elf.loads:
        if contents and (physical < 0x26000 or physical + len(contents) > 0x53000):
            raise RuntimeError('Development ELF overlaps reserved flash')
    summary = {
        'artifact_kind': 'development-ELF-NOT-qualified-firmware',
        'oracle_linked': False, 'flashable': False, 'hardware_accessed': False,
        'flash_end': max(p + len(data) for v, p, data, m in elf.loads if data),
        'ram_bss_end': elf.symbols['__bss_end__'].value,
        'stack_limit': elf.symbols['__StackLimit'].value,
        'cli_root_commands': (elf.symbols['__stop_cli_command'].value - elf.symbols['__start_cli_command'].value) // 8,
        'standalone_cli_root_commands_required': 38,
        'qualification': 'INCOMPLETE',
    }
    (OUT / 'development_elf.json').write_text(json.dumps(summary, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(summary, indent=2))
    return output


if __name__ == '__main__':
    cc.build()
    link()
