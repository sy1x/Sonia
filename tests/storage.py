"""Boot fresh guests against private raw disks. Never use the interactive volume."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

folder = Path(sys.argv[1])
suite = sys.argv[2]
vm = sys.argv[3:]


def boot(mode, path=None, diagnostic=False):
    args = vm.copy()
    if diagnostic:
        args = [arg.replace(f'{folder}/sonia.img', f'{folder}/storage/sonia.img')
                for arg in args]
    if path:
        args += ['-drive', f'file={path},format=raw,if=none,id=userdisk',
                 '-device', 'ide-hd,drive=userdisk,bus=ide.1,unit=0,serial=SONIA-USER']
    log = folder / ('boot-' + mode)
    log.mkdir(exist_ok=True)
    subprocess.run([sys.executable, 'tests/boot.py', log, mode, *args], check=True, timeout=180)


with tempfile.TemporaryDirectory(dir=folder) as tmp:
    path = Path(tmp) / 'user.img'
    subprocess.run([sys.executable, 'tools/volume.py', path], check=True)
    if suite == 'apps':
        boot('apps', path)
        boot('documents', path)
        sys.exit(0)
    boot('normal', path)
    boot('write', path, diagnostic=True)
    boot('reopen', path)
    boot('verify', path)
    # Corrupt only the most recent payload. The preceding generation must survive.
    half = path.stat().st_size // 2
    with path.open('r+b') as f:
        def generation(offset):
            f.seek(offset + 8)
            return struct.unpack('<Q', f.read(8))[0]

        start = max((0, half), key=generation)
        f.seek(start + 512)
        f.write(b'\xff')
    boot('recover', path)
    path.write_bytes(b'?' * 8192)
    boot('invalid', path)
    assert path.read_bytes() == b'?' * 8192
    boot('missing')
