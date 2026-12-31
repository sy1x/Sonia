"""Boot fresh guests against private raw disks. Never use the interactive volume."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

folder = Path(sys.argv[1])
suite = sys.argv[2]
vm = sys.argv[3:]


def boot(mode, path=None, diagnostic=False, fault=None, read_rate=None):
    args = vm.copy()
    if mode == 'normal' and '-no-reboot' in args:
        args.remove('-no-reboot')  # The shell test expects real reboots.
    if diagnostic:
        args = [arg.replace(f'{folder}/sonia.img', f'{folder}/storage/sonia.img')
                for arg in args]
    if fault:
        config = path.parent / 'fault.conf'
        action, lba = fault
        immediate = 'off' if read_rate else 'on'
        config.write_text(f'[inject-error]\nevent = "none"\niotype = "{action}"\nsector = "{lba}"\n'
                          f'errno = "5"\nonce = "off"\nimmediately = "{immediate}"\n')
        path = f'blkdebug:{config}:{path}'
    if path:
        drive = f'file={path},format=raw,if=none,id=userdisk'
        if read_rate:
            drive += f',iops_rd={read_rate}'
        args += ['-drive', drive,
                 '-device', 'ide-hd,drive=userdisk,bus=ide.1,unit=0,serial=SONIA-USER']
    log = folder / ('boot-' + mode)
    log.mkdir(exist_ok=True)
    subprocess.run([sys.executable, 'tests/boot.py', log, mode, *args], check=True, timeout=180)


def read_recovery(path):
    # Independent generations make it possible to fault each layer separately.
    image = bytearray(8192)
    for slot, generation, index_lba, data_lba, content in (
            (0, 1, 1, 2, b'older'), (4096, 2, 9, 10, b'newer')):
        data = content.ljust(512, b'\0')
        image[data_lba * 512:(data_lba + 1) * 512] = data
        index = (struct.pack('<IHH', 0, 4, len(content) + 1) + b'note' +
                 struct.pack('<II', data_lba, zlib.crc32(data)))
        struct.pack_into('<I508s', image, index_lba * 512, 0, index)
        header = struct.pack('<8sQII', b'SNIAFS02', generation, len(index), zlib.crc32(index))
        root = struct.pack('<I', index_lba)
        image[slot:slot + 24] = header
        struct.pack_into('<I', image, slot + 24, zlib.crc32(header + root))
        image[slot + 40:slot + 44] = root
    path.write_bytes(image)
    for mode, sector in (('slow', None), ('slow-header', 8),
                         ('slow-index', 9), ('slow-data', 10)):
        fault = ('read', sector) if sector is not None else None
        boot(mode, path, fault=fault, read_rate=4)
        assert path.read_bytes() == image


def seed_document(path, text):
    # Start with a v1 header without the optional settings extension.
    payload = struct.pack('<IHH', 0, 5, len(text) + 1) + b'large' + text + b'\0'
    header = struct.pack('<8sQII', b'SNIAFS01', 1, len(payload), zlib.crc32(payload))
    with path.open('r+b') as disk:
        disk.write(header + struct.pack('<I', zlib.crc32(header)))
        disk.seek(512)
        disk.write(payload)


def generations(image):
    return sorted((0, len(image) // 2),
                  key=lambda off: struct.unpack_from('<Q', image, off + 8)[0])


def inspect_volume(image, slot):
    header = image[slot:slot + 512]
    assert header[:8] == b'SNIAFS03'
    size, checksum, check = struct.unpack_from('<III', header, 16)
    assert check == zlib.crc32(header[:24] + header[40:])
    used = {0, len(image) // 1024}

    def sector(lba):
        assert 0 < lba < len(image) // 512 and lba not in used
        used.add(lba)
        return image[lba * 512:(lba + 1) * 512]

    counts = [(size + 511) // 512]
    while counts[-1] > 59:
        counts.append((counts[-1] + 63) // 64)
    pointers = header[40:]
    for count in reversed(counts):
        assert not any(pointers[count * 8:])
        pages = []
        for i in range(count):
            lba, check = struct.unpack_from('<II', pointers, i * 8)
            page = sector(lba)
            assert zlib.crc32(page) == check
            pages.append(page)
        pointers = b''.join(pages)
    if size % 512:
        assert not any(pages[-1][size % 512:])
        pages[-1] = pages[-1][:size % 512]
    index = b''.join(reversed(pages))
    assert len(index) == size and zlib.crc32(index) == checksum
    files = {}
    parents = []
    pos = 0
    while pos < size:
        depth, name, length = struct.unpack_from('<IHH', index, pos)
        pos += 8
        assert depth <= len(parents)
        parents = parents[:depth] + [index[pos:pos + name].decode()]
        pos += name
        if not length:
            continue
        refs, data = [], bytearray()
        for _ in range((length - 1 + 511) // 512):
            lba, check = struct.unpack_from('<II', index, pos)
            pos += 8
            block = sector(lba)
            assert check == zlib.crc32(block)
            refs.append(lba)
            data.extend(block)
        assert not any(data[length - 1:])
        files['/'.join(parents)] = (data[:length - 1], refs)
    assert pos == size
    return files


def allocation(path):
    # The document and its three index sectors exactly fill one generation.
    path.write_bytes(bytes(264 * 512))
    text = b'x' * 65534
    seed_document(path, text)
    legacy = path.read_bytes()
    boot('writeerror', path, fault=('write', 132))
    failed = path.read_bytes()
    assert failed[:130 * 512] == legacy[:130 * 512]
    assert failed[132 * 512:133 * 512] == bytes(512)
    assert failed != legacy
    path.write_bytes(legacy)
    boot('migrate', path)
    migrated = path.read_bytes()
    half = len(migrated) // 2
    legacy_end = 512 + ((len(text) + 14 + 511) // 512) * 512
    assert migrated[:legacy_end] == legacy[:legacy_end]
    assert inspect_volume(migrated, half)['large'][0] == text
    # Model a power loss after the data flush, before root publication.
    interrupted = migrated[:half] + bytes(512) + migrated[half+512:]
    path.write_bytes(interrupted)
    boot('legacy', path)
    assert path.read_bytes() == interrupted
    path.write_bytes(migrated)
    boot('allocate', path)
    original = path.read_bytes()
    older, newer = generations(original)
    previous, old_refs = inspect_volume(original, older)['note']
    updated, refs = inspect_volume(original, newer)['note']
    assert previous == text and updated == b'z' + text[1:]
    assert refs[0] != old_refs[0] and refs[1:] == old_refs[1:]
    def roots(slot):
        return [struct.unpack_from('<I', original, slot + 40 + 8*i)[0] for i in range(3)]

    # The first block reference is in leaf 1. Both adjacent leaves are shared.
    old_pages, pages = roots(older), roots(newer)
    assert pages[1] != old_pages[1] and pages[::2] == old_pages[::2]
    boot('readerror', path, fault=('read', pages[1]))
    assert path.read_bytes() == original
    for mode in ('badblock', 'badroot', 'badpage', 'alias'):
        image = bytearray(original)
        if mode == 'badblock':
            image[refs[0] * 512] ^= 1
        elif mode == 'badroot':
            image[newer + 40] ^= 1
        elif mode == 'badpage':
            image[pages[1] * 512] ^= 1
        else:
            # Forge a duplicate block claim with valid page, index and header CRCs.
            start = pages[1] * 512
            image[start+8:start+16] = image[start+16:start+24]
            struct.pack_into('<I', image, newer + 52, zlib.crc32(image[start:start+512]))
            index = image[pages[2]*512:pages[2]*512+12] + image[start:start+512]
            index.extend(image[pages[0]*512:(pages[0]+1)*512])
            struct.pack_into('<I', image, newer + 20, zlib.crc32(index))
            checked = image[newer:newer+24] + image[newer+40:newer+512]
            struct.pack_into('<I', image, newer + 24, zlib.crc32(checked))
        path.write_bytes(image)
        boot(mode, path)
        assert path.read_bytes() == image
    shared = bytearray(original)
    shared[refs[1] * 512] ^= 1
    path.write_bytes(shared)
    boot('shared', path)
    assert path.read_bytes() == shared
    path.write_bytes(original)
    boot('reclaim', path)
    final = path.read_bytes()
    assert inspect_volume(final, generations(final)[1])['note'][0] == updated


def metadata(path):
    # A v2 fixture with 67 logical v3 leaves, spanning two reference pages.
    image = bytearray(path.stat().st_size)

    def file_record(name, lba):
        data = b'old' + bytes(509)
        image[lba*512:(lba+1)*512] = data
        return struct.pack('<IHH', 0, len(name), 4) + name + struct.pack('<II', lba, zlib.crc32(data))

    index = bytearray(file_record(b'alpha', 1))
    for i in range(130):
        name = str(i).encode().ljust(255, b'x')
        index.extend(struct.pack('<IHH', 0, len(name), 0) + name)
    index.extend(file_record(b'tail', 2))
    header = struct.pack('<8sQII', b'SNIAFS02', 1, len(index), zlib.crc32(index))
    image[:24] = header
    struct.pack_into('<I', image, 40, 3)
    struct.pack_into('<I', image, 24, zlib.crc32(header + image[40:44]))
    for i, offset in enumerate(range(0, len(index), 508), 3):
        link = i + 1 if offset + 508 < len(index) else 0
        struct.pack_into('<I508s', image, i*512, link, index[offset:offset+508])
    broken = image.copy()
    struct.pack_into('<I', broken, 3*512, 3)
    path.write_bytes(broken)
    boot('brokenv2', path)
    assert path.read_bytes() == broken
    path.write_bytes(image)
    boot('index', path)

    def compare_pages(changed_leaf):
        disk = path.read_bytes()
        previous, latest = generations(disk)
        roots, leaves = [], []
        for slot in (previous, latest):
            inspect_volume(disk, slot)
            top = [struct.unpack_from('<I', disk, slot+40+8*j)[0] for j in range(2)]
            roots.append(top)
            leaves.append([struct.unpack_from('<I', disk, top[i//64]*512 + 8*(i%64))[0]
                           for i in range(67)])
        for pair, expected in ((roots, changed_leaf//64), (leaves, changed_leaf)):
            assert [i for i, (a, b) in enumerate(zip(*pair)) if a != b] == [expected]
        return disk, roots[1][changed_leaf//64]

    before, _ = compare_pages(66)
    boot('indexedit', path)
    disk, changed = compare_pages(0)
    assert inspect_volume(disk, generations(disk)[1])['tail'][0] == b'new'
    # Replay the edit, failing the parent write after new data and leaf writes.
    path.write_bytes(before)
    boot('indexfail', path, fault=('write', changed))
    failed = path.read_bytes()
    assert failed != before and failed[:512] == before[:512]
    assert failed[len(disk)//2:len(disk)//2+512] == before[len(disk)//2:len(disk)//2+512]
    assert inspect_volume(failed, generations(failed)[1])['tail'][0] == b'old'
    boot('indexrecover', path)
    assert path.read_bytes() == failed
    damaged = bytearray(disk)
    damaged[changed * 512 + 4] ^= 1
    path.write_bytes(damaged)
    boot('indexbad', path)
    assert path.read_bytes() == damaged
    path.write_bytes(disk)
    boot('indexverify', path)
    assert path.read_bytes() == disk


def editing(path):
    text = b'head\n' + b'x' * (65533 - 11) + b'\nfinal'
    seed_document(path, text)
    boot('editing', path)
    original = path.read_bytes()
    slot = generations(original)[1]
    assert inspect_volume(original, slot)['large'][0] == text + b'z'
    assert struct.unpack_from('<4sHH', original, slot + 28) == (b'RES1', 1024, 768)
    boot('restore', path)
    boot('reset', path)
    for mode in ('unsupported', 'damaged'):
        image = bytearray(original)
        if mode == 'unsupported':
            dims = struct.pack('<HH', 4096, 4096)
            image[slot+32:slot+40] = dims + struct.pack('<I', zlib.crc32(dims))
        else:
            image[slot+36] ^= 1
        path.write_bytes(image)
        boot(mode, path)
        assert path.read_bytes() == image


with tempfile.TemporaryDirectory(dir=folder) as tmp:
    path = Path(tmp) / 'user.img'
    subprocess.run([sys.executable, 'tools/volume.py', path], check=True)
    if suite == 'read-recovery':
        read_recovery(path)
        sys.exit(0)
    if suite == 'metadata':
        metadata(path)
        sys.exit(0)
    if suite == 'allocation':
        allocation(path)
        sys.exit(0)
    if suite == 'copy':
        boot('copying', path)
        boot('copied', path)
        path.write_bytes(bytes(8192))
        seed_document(path, b'x' * 3560)
        original = path.read_bytes()
        boot('full', path)
        assert path.read_bytes() == original
        sys.exit(0)
    if suite == 'editing':
        editing(path)
        sys.exit(0)
    if suite == 'apps':
        boot('apps', path)
        boot('documents', path)
        sys.exit(0)
    boot('normal', path)
    boot('write', path, diagnostic=True)
    boot('reopen', path)
    boot('verify', path)
    # Break the newest index, leaving the older root and shared sectors intact.
    image = bytearray(path.read_bytes())
    start = generations(image)[1]
    index = struct.unpack_from('<I', image, start + 40)[0]
    image[index * 512 + 4] ^= 1
    path.write_bytes(image)
    boot('recover', path)
    path.write_bytes(b'?' * 8192)
    boot('invalid', path)
    assert path.read_bytes() == b'?' * 8192
    boot('missing')
