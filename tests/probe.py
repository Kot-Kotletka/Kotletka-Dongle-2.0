"""Link TEST_ONLY images from the real firmware sources. No device IO.

The pinned compiler and SDK come from --deps-root of build.py: set
CAT_DEPS_ROOT when they are not inside this project.
"""
from pathlib import Path
import os
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
import build_device_objects as device
from elf32 import Elf32

DEPS = Path(os.environ.get('CAT_DEPS_ROOT', ROOT))
device.TOOLS = DEPS/device.LOCK['toolchain']['directory']/'bin'
device.SDK = DEPS/device.LOCK['sdk']['directory']
COMPILER = device.TOOLS/'arm-none-eabi-gcc.exe'


def link(name, script, sources, libraries=False):
    if not COMPILER.is_file(): raise RuntimeError('Pinned compiler not found: set CAT_DEPS_ROOT (README_RU.txt)')
    output = ROOT/'build/tests'
    output.mkdir(parents=True, exist_ok=True)
    image = output/('TEST_ONLY_%s.elf' % name)
    command = [str(COMPILER), *device.flags(), '-nostdlib', '-Wl,-T,'+str(ROOT/'tests/fixtures'/script),
               *(str(ROOT/source) for source in sources)]
    if libraries: command += ['-Wl,--start-group', '-lc', '-lgcc', '-Wl,--end-group']
    result = subprocess.run([*command, '-o', str(image)], capture_output=True, text=True)
    if result.returncode: raise RuntimeError(result.stderr)
    return Elf32(image)
