"""Compile relocatable device objects, WITHOUT oracle code or fixed-RAM bindings.

This is the dependency-closure stage, not an executable or a flash package. All
unresolved APIs and active IRQs are reported. No generated success stubs, old
stock text, or --unresolved-symbols=ignore-all are allowed here.
"""
import json
import hashlib
import re
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
LOCK = json.loads((ROOT / 'dependencies.lock.json').read_text(encoding='utf-8'))
TOOLS = ROOT / LOCK['toolchain']['directory'] / 'bin'
SDK = ROOT / LOCK['sdk']['directory']
OUT = ROOT / 'build/device'
PROFILE_FLAGS = []

# Required standalone/CDC/DTM handlers. I2S was explicitly removed with HMD audio;
# TIMER1 remains because factory DTM can select it independently of CAT.
REQUIRED_IRQS = (
    'HardFault_Handler',
    'POWER_CLOCK_IRQHandler', 'RADIO_IRQHandler', 'GPIOTE_IRQHandler',
    'TIMER1_IRQHandler', 'TIMER2_IRQHandler', 'RNG_IRQHandler', 'WDT_IRQHandler',
    'RTC1_IRQHandler', 'SWI1_EGU1_IRQHandler', 'SWI2_EGU2_IRQHandler',
    'SWI3_EGU3_IRQHandler', 'TIMER3_IRQHandler', 'TIMER4_IRQHandler',
    'USBD_IRQHandler', 'CRYPTOCELL_IRQHandler',
)


def flags():
    return ['-mcpu=cortex-m4', '-mthumb', '-mfloat-abi=soft', '-ffreestanding',
            '-fno-builtin', '-fno-common', '-fno-strict-aliasing', '-fshort-enums', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
            '-ffunction-sections', '-fdata-sections', '-DNRF52840_XXAA', '-std=c11',
            '-Os', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT / 'src'),
            '-I', str(SDK / 'modules/nrfx/mdk'),
            '-I', str(SDK / 'components/toolchain/cmsis/include'), *PROFILE_FLAGS]


def sdk_flags():
    manifest = json.loads((ROOT / 'firmware/sdk_components.json').read_text())
    # SDK SVC naked functions consume arguments in assembly, not C expressions.
    result = [*flags(), '-fshort-enums', '-Wno-unused-parameter',
              '-Wno-expansion-to-defined', '-I', str(ROOT / 'firmware'),
              '-I', str(ROOT / 'firmware/vendor/usb'),
              '-I', str(ROOT / 'firmware/vendor/dtm'),
              '-I', str(ROOT / 'firmware/vendor/serialization'),
              '-I', str(ROOT / 'firmware/vendor/softdevice'),
              '-include', str(ROOT / 'firmware/sdk_section_compat.h'),
              '-include', str(ROOT / 'firmware/vendor/serialization/ser_config.h')]
    result += ['-D' + name for name in manifest['defines']]
    for path in manifest['includes']:
        result += ['-I', str(SDK / path)]
    # The stock image names its SDK files relative to Valve's build folder.
    names = manifest['stock_file_names']
    result.append('-fmacro-prefix-map=%s=%s' % (SDK, names['sdk_tree']))
    # A header found through an include folder: GCC joins folder and name with '/',
    # the stock compiler with '\'. One map per folder puts the stock separator back;
    # deeper folders come later because GCC tries the last map first.
    folders = sorted(names.get('header_folders', []), key=len)
    for path in folders:
        result.append('-fmacro-prefix-map=%s\\=%s\\' % (SDK / path, stock_file_name(manifest, path)))
    # A vendored header is named as the SDK header it replaces.
    provenance = json.loads((ROOT / 'firmware/vendor/provenance.json').read_text(encoding='utf-8'))
    for item in provenance['files']:
        if item['destination'].endswith('.h') and item['source'].rsplit('/', 1)[0] in folders:
            result.append('-fmacro-prefix-map=%s=%s' % (ROOT / item['destination'],
                                                        stock_file_name(manifest, item['source'])))
    return result


def stock_file_name(manifest, sdk_relative):
    """__FILE__ of one SDK file as the stock image has it (Valve built two SDK trees)."""
    names = manifest['stock_file_names']
    tree = names['connectivity_tree'] if sdk_relative in names['connectivity_tree_sources'] else names['sdk_tree']
    return tree + '\\' + sdk_relative.replace('/', '\\')


def stock_file_option(manifest, source, sdk_relative):
    # Given after the tree-wide map of sdk_flags(), so GCC tries it first.
    return '-fmacro-prefix-map=%s=%s' % (source, stock_file_name(manifest, sdk_relative))


def checked_run(command):
    if len(subprocess.list2cmdline(command)) > 30000:
        # Windows takes at most 32767 characters. GCC reads the same arguments
        # in the same order from a file, so the project path may be long.
        quoted = ('"%s"\n' % a.replace('\\', '\\\\').replace('"', '\\"') for a in command[1:])
        arguments = OUT / 'arguments.rsp'
        arguments.write_bytes(''.join(quoted).encode('mbcs'))
        command = [command[0], '@' + str(arguments)]
    run = subprocess.run(command, capture_output=True, text=True)
    if run.returncode:
        (OUT / 'compile_error.txt').write_text(run.stdout + run.stderr, encoding='utf-8')
        raise RuntimeError('\n'.join(run.stderr.splitlines()[:35]) + '\nSee %s' % (OUT / 'compile_error.txt'))


def symbol_inventory(obj):
    text = subprocess.check_output([str(TOOLS / 'arm-none-eabi-nm.exe'), '-S', str(obj)], text=True)
    symbols, unresolved = {}, []
    for line in text.splitlines():
        fields = line.split()
        if len(fields) == 2 and fields[0] == 'U':
            unresolved.append(fields[1])
        elif len(fields) == 4:
            symbols[fields[3]] = {'value': int(fields[0], 16), 'size': int(fields[1], 16), 'type': fields[2]}
    return symbols, sorted(unresolved)


def build():
    OUT.mkdir(parents=True, exist_ok=True)
    compiler = str(TOOLS / 'arm-none-eabi-gcc.exe')
    objects = []
    for folder in ('src', 'firmware'):
        for source in sorted((ROOT / folder).glob('*.c')):
            obj = OUT / f'{folder}_{source.stem}.o'
            options = sdk_flags() if source.name.startswith('sdk_') or source.name == 'stock_cli_commands.c' else flags()
            if folder == 'src':
                options += ['-include', str(ROOT / 'firmware/stock_log_relocate.h')]
            checked_run([compiler, *options, '-c', str(source), '-o', str(obj)])
            objects.append(obj)
    manifest = json.loads((ROOT / 'firmware/sdk_components.json').read_text())
    for relative in manifest['sources']:
        source = SDK / relative
        obj = OUT / ('sdk_' + relative.replace('/', '_') + '.o')
        checked_run([compiler, *sdk_flags(), *manifest.get('source_flags', {}).get(relative, []),
                     stock_file_option(manifest, source, relative), '-c', str(source), '-o', str(obj)])
        objects.append(obj)
    provenance = json.loads((ROOT / 'firmware/vendor/provenance.json').read_text(encoding='utf-8'))
    upstream = {item['destination']: item['source'] for item in provenance['files']}
    for relative in manifest.get('project_sources', []):
        source = ROOT / relative
        obj = OUT / ('project_' + relative.replace('/', '_') + '.o')
        checked_run([compiler, *sdk_flags(), stock_file_option(manifest, source, upstream[relative]),
                     '-c', str(source), '-o', str(obj)])
        objects.append(obj)
    libraries = []
    for library in manifest.get('libraries', []):
        path = SDK / library['path']
        if hashlib.sha256(path.read_bytes()).hexdigest() != library['sha256']:
            raise ValueError('SDK library checksum mismatch: ' + library['path'])
        for member in library.get('explicit_members', []):
            if not re.fullmatch(r'[A-Za-z0-9_.-]+', member):
                raise ValueError('Invalid SDK archive member name')
            # Make the real CryptoCell IRQ a required object. A weak startup
            # trap must not prevent archive extraction from supplying the IRQ.
            # ar p uses text stdout on this Windows toolchain and inserts CRs
            # into binary ELF bytes. Extract directly to a generated file.
            extracted = OUT / ('vendor_' + member)
            subprocess.run([str(TOOLS / 'arm-none-eabi-ar.exe'), 'x', str(path), member], cwd=OUT, check=True)
            extracted.write_bytes((OUT / member).read_bytes())
            objects.append(extracted)
        libraries.append(path)
    combined = OUT / 'application_unresolved.o'
    checked_run([compiler, '-mcpu=cortex-m4', '-mthumb', '-mfloat-abi=soft',
                 '-nostdlib', '-r', *map(str, objects), *map(str, libraries), '-o', str(combined)])
    symbols, unresolved = symbol_inventory(combined)
    absent = [name for name in manifest['required_exports'] if symbols.get(name, {}).get('type') != 'T']
    if absent:
        raise RuntimeError('SDK config did not compile the required implementation(s): ' + ', '.join(absent))
    missing_irqs = [name for name in REQUIRED_IRQS if symbols.get(name, {}).get('type') != 'T']
    state, _ = symbol_inventory(OUT / 'firmware_stock_state.o')
    result = {
        'schema': 1, 'artifact_kind': 'relocatable-object-NOT-firmware',
        'artifact': str(combined.relative_to(ROOT)), 'oracle_linked': False,
        'old_fixed_ram_bindings': False, 'device_build_reads_reference_image': False,
        'owned_application_objects': len(state), 'sdk_source_files': len(manifest['sources']),
        'adapted_sdk_source_files': len(manifest.get('project_sources', [])),
        'sdk_libraries': [lib['path'] for lib in manifest.get('libraries', [])],
        'unresolved_functions_or_objects': unresolved,
        'active_irqs_missing_strong_handler': missing_irqs,
        'linker_script': 'firmware/application.ld',
        'standalone_firmware_ready': False, 'flashable': False, 'hardware_accessed': False,
    }
    (OUT / 'closure.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(result, indent=2))
    return result


if __name__ == '__main__':
    build()
