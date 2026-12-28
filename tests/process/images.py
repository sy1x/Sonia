"""Generate deliberately invalid ELF variants for the guest loader tests."""
from pathlib import Path
import struct
import sys

folder = Path(sys.argv[1])
image = (folder / 'check').read_bytes()
phoff, = struct.unpack_from('<Q', image, 32)
stride, count = struct.unpack_from('<HH', image, 54)
loads = [i for i in range(phoff, phoff + stride * count, stride)
         if struct.unpack_from('<I', image, i)[0] == 1]
ro, code, data = loads


def change(name, offset, fmt, value):
    variant = bytearray(image)
    struct.pack_into('<' + fmt, variant, offset, value)
    (folder / name).write_bytes(variant)


(folder / 'short').write_bytes(image[:40])
change('machine', 18, 'H', 3)
change('table', 32, 'Q', 2**64 - 8)
change('dynamic', ro, 'I', 2)
change('wx', code + 4, 'I', 7)
change('outside', code + 8, 'Q', 2**64 - 1)
change('align', code + 48, 'Q', 3)
change('entry', 24, 'Q', 0x200000)
change('overlap', ro + 40, 'Q', 8192)
change('range', ro + 16, 'Q', 0xffffffff80000000)
change('huge', data + 40, 'Q', 1 << 34)
