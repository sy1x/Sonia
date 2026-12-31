"""Construct a deterministic MBR disk with one FAT16 EFI system partition."""
import argparse
import pathlib
import re
import struct
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--tool', action='append', default=[], type=pathlib.Path)
parser.add_argument('kernel', type=pathlib.Path)
parser.add_argument('target', type=pathlib.Path)
parser.add_argument('programs', nargs='*', type=pathlib.Path)
args = parser.parse_args()

sector = 512
start = 2048
count = 65536
disk = bytearray((start + count) * sector)
disk[446:462] = struct.pack('<B3sB3sII', 0, b'\x20\x21\0', 0xef,
                            b'\xfe\xff\xff', start, count)
disk[510:512] = b'\x55\xaa'
esp = memoryview(disk)[start * sector:]
# Two sectors per cluster, two 128-sector FATs, 512 root entries.
struct.pack_into('<3s8sHBHBHHBHHHII3BI11s8s', esp, 0,
                 b'\xeb\x3c\x90', b'SONIA   ', sector, 2, 1, 2, 512, 0,
                 0xf8, 128, 63, 255, start, count, 128, 0, 41,
                 0x534f4e49, b'NO NAME    ', b'FAT16   ')
esp[510:512] = b'\x55\xaa'
fat = esp[sector:129 * sector]
struct.pack_into('<HH', fat, 0, 0xfff8, 0xffff)
root = esp[257 * sector:289 * sector]
data = esp[289 * sector:]
available = 2


def entry(directory, index, name, cluster, length=0, kind=16):
    struct.pack_into('<11sB10xHHHI', directory, index * 32,
                     name.encode(), kind, 0, 33, cluster, length)


def allocate(size):
    global available
    first = available
    available += (size + 1023) // 1024
    if available - 2 > len(data) // 1024:
        raise ValueError('EFI partition full')
    for i in range(first, available):
        struct.pack_into('<H', fat, i * 2, i + 1 if i + 1 < available else 0xffff)
    return first, data[(first - 2) * 1024:(available - 2) * 1024]


def directory(parent, name, parent_cluster):
    cluster, buf = allocate(1024)
    entry(parent, 2 if parent_cluster else 0, name, cluster)
    entry(buf, 0, '.', cluster)
    entry(buf, 1, '..', parent_cluster)
    return cluster, buf


def install(folder, index, name, path):
    content = path if isinstance(path, bytes) else pathlib.Path(path).read_bytes()
    cluster, buf = allocate(len(content))
    buf[:len(content)] = content
    entry(folder, index, name, cluster, len(content), 32)


efi_id, efi = directory(root, 'EFI', 0)
_, boot = directory(efi, 'BOOT', efi_id)
install(boot, 2, 'BOOTX64 EFI', 'vendor/limine/BOOTX64.EFI')
config = pathlib.Path('boot/limine.conf').read_bytes()
names = set()
for index, path in enumerate(args.tool + args.programs, 4):
    name = path.name
    if index >= 512 or name in names or not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.-]{0,254}', name):
        raise ValueError(f'Invalid or duplicate module name: {name}')
    names.add(name)
    if not path.stat().st_size:
        raise ValueError('Empty module')
    install(root, index, f'M{index:07d}ELF', path)
    # A leading plus marks a bundled tool and cannot occur in a module basename.
    module_string = '+' + name if index - 4 < len(args.tool) else name
    config += f'    module_path: boot():/M{index:07d}.ELF\n    module_string: {module_string}\n'.encode()
install(root, 2, 'LIMINE  CNF', config)
# limine.conf requires a VFAT long name (four-letter extension).
checksum = 0
for byte in root[64:75]:
    checksum = (((checksum & 1) << 7) + (checksum >> 1) + byte) & 255
name = 'limine.conf\0\uffff'.encode('utf-16le')
struct.pack_into('<B10sBBB12sH4s', root, 32, 0x41, name[:10], 15, 0,
                 checksum, name[10:22], 0, name[22:])
install(root, 3, 'SONIA   ELF', args.kernel)
esp[129 * sector:257 * sector] = fat
target = args.target
if not target.exists() or target.read_bytes() != disk:
    with tempfile.NamedTemporaryFile(dir=target.parent, delete=False) as output:
        output.write(disk)
    pathlib.Path(output.name).replace(target)
