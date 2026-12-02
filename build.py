"""Build the three Kotletka Dongle 2.0 images from one C tree.

  usb      Nordic USB DFU bootloader boards without an amplifier  -> CAT_<v>_USB_DFU.zip
  nano     nice!nano and other UF2 bootloader boards               -> CAT_<v>_NANO.uf2
  holyiot  HOLYIOT-21017 (RFX2401C amplifier always on)            -> CAT_<v>_HOLYIOT21017_DFU.zip

No HID, USB, serial or flash operations.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import sys

VERSION = '1.4.27'
APPLICATION_VERSION = 10427          # DFU init packet: 10000 + version digits, as earlier releases
ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / 'tools'))
import build_device_objects as cc
import build_device_elf as ld
import dfu_package
from elf32 import Elf32
from image_layout import application_bytes, nano_uf2

PROFILES = {
    # name: (file suffix, bootloader convention, amplifier always on)
    'usb': ('USB', 0, 0),
    'nano': ('NANO', 1, 0),
    'holyiot': ('HOLYIOT21017', 0, 1),
}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def firmware_sources():
    paths = [ROOT / 'dependencies.lock.json']
    for name in ('src', 'firmware'):
        paths.extend(p for p in (ROOT / name).rglob('*') if p.is_file())
    return {p.relative_to(ROOT).as_posix(): digest(p.read_bytes().replace(b'\r\n', b'\n')) for p in paths}


def build(profile, sdk, toolchain, verify):
    suffix, nano, fixed_rfx = PROFILES[profile]
    ref = json.loads((ROOT / 'reference/builds.json').read_bytes()).get(profile, {})
    cc.SDK, cc.TOOLS = sdk, toolchain / 'bin'
    compiler = cc.TOOLS / 'arm-none-eabi-gcc.exe'
    if not compiler.is_file() or not (sdk / 'modules/nrfx/mdk/nrf52840.h').is_file():
        raise SystemExit('Dependencies not found: run tools/bootstrap_dependencies.py or pass --deps-root.')
    if verify:
        if digest(compiler.read_bytes()) != ref.get('compiler_sha256'):
            raise SystemExit('Compiler differs from the reference.')
        expected = json.loads((ROOT / 'reference/clean-sources.json').read_bytes())
        actual = firmware_sources()
        if actual != expected:
            raise SystemExit('Source changed: ' + ', '.join(sorted(k for k in actual.keys() | expected.keys()
                             if actual.get(k) != expected.get(k))) + '. Build without --verify after editing.')
    dest = ROOT / 'build' / profile
    cc.OUT = dest / 'obj'
    # A fixed name instead of the checkout path keeps builds independent of the folder.
    cc.PROFILE_FLAGS = [f'-fmacro-prefix-map={ROOT}=kotletka',
                        f'-DCAT_NICENANO_UF2={nano}', f'-DCAT_FIXED_RFX2401C={fixed_rfx}']
    closure = cc.build()
    if closure['active_irqs_missing_strong_handler']:
        raise RuntimeError(str(closure['active_irqs_missing_strong_handler']))
    executable = ld.link()
    elf = Elf32(executable)
    if elf.symbols['__StackLimit'].value - elf.symbols['__bss_end__'].value < 24576:
        raise RuntimeError('Insufficient RAM margin')
    app = application_bytes(elf)
    stem = f'CAT_{VERSION}_{suffix}'
    images = {stem + '.bin': app}
    if nano:
        images[stem + '.uf2'] = nano_uf2(app)
    else:
        images[stem + '_DFU.zip'] = dfu_package.package(app, stem, APPLICATION_VERSION)
    sums = {name: digest(image) for name, image in images.items()}
    elf_sha = digest(executable.read_bytes())
    pinned = ref.get('images', {})
    matches = elf_sha == ref.get('elf_sha256') and sums == pinned
    if verify and not matches:
        raise SystemExit(f'{profile}: image differs from the pinned {VERSION}: {sums}')
    for name, image in images.items():
        (dest / name).write_bytes(image)
    shutil.copy2(executable, dest / (stem + '.elf'))
    shutil.copy2(executable.with_suffix('.map'), dest / (stem + '.map'))
    result = dict(profile=profile, version=VERSION, bytes=len(app), hashes=sums, elf_sha256=elf_sha,
                  matches_reference=matches, verified=verify, hardware_accessed=False)
    (dest / 'build-info.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(profile, len(app), sums, 'matches reference:', matches, flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('profile', choices=(*PROFILES, 'all'))
    ap.add_argument('--verify', action='store_true', help='check sources, compiler and images against reference/')
    ap.add_argument('--deps-root', type=Path, default=ROOT, help='Directory containing the pinned .tools tree')
    ap.add_argument('--sdk', type=Path)
    ap.add_argument('--toolchain', type=Path)
    a = ap.parse_args()
    sdk = (a.sdk or a.deps_root / cc.LOCK['sdk']['directory']).resolve()
    tc = (a.toolchain or a.deps_root / cc.LOCK['toolchain']['directory']).resolve()
    for p in PROFILES if a.profile == 'all' else (a.profile,):
        build(p, sdk, tc, a.verify)


if __name__ == '__main__':
    main()
