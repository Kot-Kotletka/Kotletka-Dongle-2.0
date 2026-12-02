"""Install pinned development tools locally; no firmware/device operations."""
import hashlib
import json
from pathlib import Path, PurePosixPath
import shutil
import stat
import tempfile
import urllib.request
import zipfile

ROOT=Path(__file__).resolve().parents[1]
LOCK=json.loads((ROOT/'dependencies.lock.json').read_text(encoding='utf-8'))


def install(name):
    spec=LOCK[name]
    dest=ROOT/spec['directory']
    marker=dest/('bin/arm-none-eabi-gcc.exe' if name=='toolchain' else 'modules/nrfx/mdk/nrf52840.h')
    if marker.is_file():
        print(f'{name}: present at {dest}')
        return
    archive=ROOT/'.tools/downloads'/spec['archive']
    archive.parent.mkdir(parents=True,exist_ok=True)
    if not archive.exists():
        with urllib.request.urlopen(spec['url'],timeout=60) as remote, archive.open('xb') as output:
            shutil.copyfileobj(remote,output)
    if hashlib.sha256(archive.read_bytes()).hexdigest()!=spec['sha256']:
        raise ValueError(f'{name}: archive SHA-256 mismatch; no extraction performed')
    stage=Path(tempfile.mkdtemp(prefix='extract-',dir=ROOT/'.tools')).resolve()
    with zipfile.ZipFile(archive) as source:
        for member in source.infolist():
            parts=PurePosixPath(member.filename.replace('\\','/'))
            if parts.is_absolute() or '..' in parts.parts or stat.S_ISLNK(member.external_attr>>16):
                raise ValueError('Unsafe archive member')
            target=(stage/str(parts)).resolve()
            if not target.is_relative_to(stage):raise ValueError('Archive path escapes extraction directory')
        source.extractall(stage)
    wanted='arm-none-eabi-gcc.exe' if name=='toolchain' else 'nrf52840.h'
    candidates=list(stage.rglob(wanted))
    if len(candidates)!=1:raise ValueError(f'{name}: unexpected archive layout')
    tree=candidates[0].parents[1 if name=='toolchain' else 3].resolve()
    dest=dest.resolve()
    if not tree.is_relative_to(stage) or not dest.is_relative_to((ROOT/'.tools').resolve()):
        raise ValueError('Invalid source/destination for installing the tool')
    if dest.exists():raise ValueError('Refusing to overwrite an existing dependency directory')
    dest.parent.mkdir(parents=True,exist_ok=True)
    tree.rename(dest)
    print(f'{name}: installed {spec["version"]}')


if __name__=='__main__':
    for name in ('sdk','toolchain'):install(name)
