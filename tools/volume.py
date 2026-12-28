"""Create an empty Sonia user volume without replacing an existing file."""
from pathlib import Path
import stat
import struct
import sys
import zlib


def create(path):
    header = struct.pack('<8sQII', b'SNIAFS03', 1, 0, 0)
    with path.open('xb') as disk:
        disk.write(header + struct.pack('<I', zlib.crc32(header + bytes(472))))
        disk.truncate(8 * 1024 * 1024)


if __name__ == '__main__':
    path = Path(sys.argv[1])
    if path.parent.is_symlink():
        sys.exit('Refusing linked volume directory')
    path.parent.mkdir(exist_ok=True)
    try:
        info = path.lstat()
    except FileNotFoundError:
        create(path)
    else:
        if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
            sys.exit('Expected an unlinked regular volume image')
        if info.st_size != 8 * 1024 * 1024:
            sys.exit('Unexpected volume size. Existing file preserved.')
